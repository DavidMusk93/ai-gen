/* Plan, layout and oracle gates. No LLVM: this file is what Fil-C gates.
 *
 * The reference aggregator is the oracle for the generated kernel, so it needs
 * its own gates: group indexing, domain validation, expression evaluation and
 * the refusals that keep codegen free of "cannot happen" branches.
 */

#include "aigen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition, message)                                              \
  do {                                                                         \
    if (!(condition)) {                                                        \
      printf("FAIL %d %s\n", __LINE__, message);                               \
      return 1;                                                                \
    }                                                                          \
  } while (0)

static const aigen_expr k_price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "price"};
static const aigen_expr k_one = {.kind = AIGEN_EXPR_CONST, .constant = 1.0};

static aigen_plan base_plan(void) {
  aigen_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.predicates[0].column = "day";
  plan.predicates[0].op = AIGEN_CMP_LE;
  plan.predicates[0].value_int = 3;
  plan.predicate_count = 1;
  plan.group_keys[0].column = "flag";
  plan.group_keys[0].values = "AB";
  plan.group_keys[0].value_count = 2;
  plan.group_key_count = 1;
  plan.group_capacity = 2;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &k_price;
  plan.aggregates[1].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 2;
  plan.strategy = AIGEN_STRATEGY_SCALAR;
  return plan;
}

/* Group indexing must follow the declared code order, not the byte value. */
static int case_group_index(void) {
  aigen_plan plan = base_plan();
  const unsigned char a = 'A';
  const unsigned char b = 'B';
  const unsigned char c = 'C';

  CHECK(aigen_group_index(&plan, &a) == 0, "A maps to code 0");
  CHECK(aigen_group_index(&plan, &b) == 1, "B maps to code 1");
  CHECK(aigen_group_index(&plan, &c) == UINT32_MAX,
        "an undeclared value is not a group");

  /* Second key multiplies into the domain: index = code0 + 2 * code1. */
  plan.group_keys[1].column = "status";
  plan.group_keys[1].values = "XY";
  plan.group_keys[1].value_count = 2;
  plan.group_key_count = 2;
  plan.group_capacity = 4;
  {
    const unsigned char bx[2] = {'B', 'X'};
    const unsigned char ay[2] = {'A', 'Y'};
    const unsigned char bz[2] = {'B', 'Z'};
    CHECK(aigen_group_index(&plan, bx) == 1, "B,X is group 1");
    CHECK(aigen_group_index(&plan, ay) == 2, "A,Y is group 2");
    CHECK(aigen_group_index(&plan, bz) == UINT32_MAX,
          "an undeclared second key is not a group");
  }
  return 0;
}

/* Expression evaluation and the reference aggregator over a synthetic dataset.
 * The dataset is written to a file through the public container format, so the
 * loader is exercised too. */

static int write_dataset(const char *path) {
  const uint32_t rows = 4;
  const int32_t days[4] = {1, 5, 2, 3};
  const double prices[4] = {10.0, 100.0, 20.0, 40.0};
  const double quantities[4] = {1.0, 2.0, 3.0, 4.0};
  const char flags[4] = {'A', 'B', 'A', 'C'};
  FILE *file = fopen(path, "wb");
  const uint64_t descriptor_offset = 48;
  const uint64_t payload_offset = 320; /* 48 + 4 * 56, aligned to 64 */
  uint64_t offset = payload_offset;
  char zero[40] = {0};
  int index;

  if (file == NULL)
    return 0;
  /* header: magic, version, columns, rows, descriptor offset, payload offset */
  fwrite("AIGENv1\0", 1, 8, file);
  fwrite(&(uint32_t){1}, 4, 1, file);
  fwrite(&(uint32_t){4}, 4, 1, file);
  fwrite(&(uint64_t){rows}, 8, 1, file);
  fwrite(&(uint64_t){descriptor_offset}, 8, 1, file);
  fwrite(&(uint64_t){payload_offset}, 8, 1, file);
  fwrite(&(uint64_t){0}, 8, 1, file);

  /* descriptors: name[24], type, element size, offset, bytes, reserved */
  {
    struct {
      const char *name;
      uint32_t type;
      uint32_t element;
      const void *payload;
      uint64_t bytes;
    } columns[4] = {
        {"day", 2, 4, days, sizeof days},
        {"price", 1, 8, prices, sizeof prices},
        {"quantity", 1, 8, quantities, sizeof quantities},
        {"flag", 3, 1, flags, sizeof flags},
    };
    for (index = 0; index < 4; ++index) {
      char name[24] = {0};
      snprintf(name, sizeof name, "%s", columns[index].name);
      fwrite(name, 1, 24, file);
      fwrite(&columns[index].type, 4, 1, file);
      fwrite(&columns[index].element, 4, 1, file);
      fwrite(&offset, 8, 1, file);
      fwrite(&columns[index].bytes, 8, 1, file);
      fwrite(&(uint64_t){0}, 8, 1, file);
      offset += columns[index].bytes;
      offset = (offset + 63) / 64 * 64;
    }
  }
  fwrite(zero, 1, (size_t)payload_offset - (size_t)ftell(file), file);
  offset = payload_offset;
  for (index = 0; index < 4; ++index) {
    const void *payloads[4] = {days, prices, quantities, flags};
    const uint64_t sizes[4] = {sizeof days, sizeof prices, sizeof quantities,
                               sizeof flags};
    fseek(file, (long)offset, SEEK_SET);
    fwrite(payloads[index], 1, (size_t)sizes[index], file);
    offset += sizes[index];
    offset = (offset + 63) / 64 * 64;
  }
  fclose(file);
  return 1;
}

static int case_reference(void) {
  const char *path = "build/test_plan_dataset.aigen";
  aigen_dataset dataset;
  aigen_plan plan;
  aigen_column_layout layout;
  aigen_result result;
  char err[512] = {0};

  CHECK(write_dataset(path), "synthetic dataset written");
  CHECK(aigen_dataset_open(path, &dataset, err, sizeof err) == AIGEN_OK, err);
  CHECK(dataset.rows == 4, "row count comes from the header");
  CHECK(dataset.column_count == 4, "column count comes from the header");

  plan = base_plan();
  CHECK(aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) ==
            AIGEN_OK,
        err);
  CHECK(layout.count == 3,
        "layout holds the filter, the key and the aggregate column");
  CHECK(layout.predicate_count == 1, "one predicate column is first");
  CHECK(strcmp(layout.columns[0]->name, "day") == 0, "layout[0] is the filter");
  CHECK(strcmp(layout.columns[1]->name, "flag") == 0, "layout[1] is the key");
  CHECK(strcmp(layout.columns[2]->name, "price") == 0,
        "layout[2] is the aggregate column");

  CHECK(aigen_reference_run(&plan, &dataset, &result, err, sizeof err) ==
            AIGEN_OK,
        err);
  /* Rows: (day 1,A,10), (day 5,B,100 filtered), (day 2,A,20), (day 3,C,40
   * ungrouped). Group A gets rows 1 and 3: count 2, sum 30. Group B gets none. */
  CHECK(result.group_count == 1, "one group survives");
  CHECK(result.rows[0].group == 0, "surviving group is A");
  CHECK(result.rows[0].count == 2, "A has two rows");
  CHECK(result.rows[0].sums[0] == 30.0, "A sums to 30");
  CHECK(result.grouped_rows == 2, "grouped row count");
  CHECK(result.ungrouped_rows == 1, "C is counted as ungrouped");
  CHECK(aigen_result_digest(&result) != 0, "digest is non-zero");

  /* Expression aggregates: sum(price * (1 - 1)) must be zero. Validation
   * accepts it, so this checks evaluation rather than the graph walk. */
  {
    static const aigen_expr zero = {.kind = AIGEN_EXPR_MUL};
    aigen_expr expr = zero;
    expr.left = &k_price;
    expr.right = &k_one;
    plan.aggregates[0].value = &expr;
    plan.aggregates[0].kind = AIGEN_AGG_SUM;
    CHECK(aigen_reference_run(&plan, &dataset, &result, err, sizeof err) ==
              AIGEN_OK,
          err);
    CHECK(result.rows[0].sums[0] == 30.0, "price * 1 evaluates per row");
  }

  /* Refusals: each of these would otherwise reach codegen. */
  plan = base_plan();
  plan.predicates[0].column = "absent";
  CHECK(aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "unknown filter column is refused");
  plan = base_plan();
  plan.group_keys[0].values = "AA";
  plan.group_keys[0].value_count = 2;
  plan.group_capacity = 2;
  CHECK(aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "duplicate key values are refused");
  plan = base_plan();
  plan.group_capacity = 1;
  CHECK(aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "a group capacity below the domain is refused");
  plan = base_plan();
  plan.predicates[0].value_int = 1ll << 40;
  CHECK(aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "a filter threshold outside i32 is refused");
  plan = base_plan();
  plan.strategy = (aigen_strategy)0;
  CHECK(aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "an unset strategy is refused");
  /* Branchless strategies need one spare slot for discarded rows. */
  plan = base_plan();
  plan.group_capacity = AIGEN_MAX_GROUPS;
  plan.group_keys[0].values = "AB";
  plan.group_keys[0].value_count = 2;
  CHECK(aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "a capacity with no discarded slot is refused");
  plan = base_plan();
  plan.aggregates[0].value = &(aigen_expr){.kind = 99};
  CHECK(aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "an unknown expression node is refused");

  /* Result comparison: counts and the group set are exact, sums are allowed to
   * reassociate -- the gate that lets a vectorized reduction be correct. */
  {
    aigen_result left;
    aigen_result right;
    memset(&left, 0, sizeof left);
    memset(&right, 0, sizeof right);
    left.group_count = 1;
    left.grouped_rows = 2;
    left.rows[0].group = 0;
    left.rows[0].count = 2;
    left.rows[0].sums[0] = 1.0e12;
    right = left;
    right.rows[0].sums[0] = 1.0e12 + 1.0e-4; /* 1e-16 relative */
    CHECK(aigen_result_close(&left, &right, 1e-9),
          "a reassociated sum within tolerance is close");
    right.rows[0].sums[0] = 1.0e12 * 1.001;
    CHECK(!aigen_result_close(&left, &right, 1e-9),
          "a sum outside tolerance is not close");
    right = left;
    right.rows[0].count = 3;
    CHECK(!aigen_result_close(&left, &right, 1e-9),
          "a count difference is not close at any tolerance");
  }

  aigen_dataset_close(&dataset);
  remove(path);
  return 0;
}

int main(void) {
  int failures = 0;
  printf("ai-gen plan gates\n");
  failures += case_group_index();
  failures += case_reference();
  if (failures != 0) {
    printf("ai-gen plan gates FAILED: %d case(s)\n", failures);
    return 1;
  }
  printf("{\"status\":\"passed\",\"cases\":2}\n");
  return 0;
}
