#define _POSIX_C_SOURCE 200809L
#include "aigen_raw_source.h"
#include "aigen_tsv_sink.h"

#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void) {
  struct timespec value;
  clock_gettime(CLOCK_MONOTONIC_RAW, &value);
  return (uint64_t)value.tv_sec * 1000000000u + (uint64_t)value.tv_nsec;
}

static int raw_path(char *out, size_t capacity, const char *directory,
                    const char *name) {
  int written = snprintf(out, capacity, "%s/%s.tsv", directory, name);
  return written > 0 && (size_t)written < capacity;
}

static int days_from_civil(int year, unsigned month, unsigned day) {
  year -= month <= 2;
  int era = (year >= 0 ? year : year - 399) / 400;
  unsigned yoe = (unsigned)(year - era * 400);
  unsigned doy = (153u * (month + (month > 2 ? -3 : 9)) + 2u) / 5u + day - 1u;
  unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return era * 146097 + (int)doe - 719468;
}

static const aigen_raw_column Q21_LINEITEM[] = {
    {"l_orderkey", AIGEN_RAW_I32},
    {"l_suppkey", AIGEN_RAW_I32},
    {"l_commitdate", AIGEN_RAW_DATE},
    {"l_receiptdate", AIGEN_RAW_DATE},
};
static const aigen_raw_column Q21_ORDERS[] = {
    {"o_orderkey", AIGEN_RAW_I32},
    {"o_orderstatus", AIGEN_RAW_STR},
};
static const aigen_raw_column Q21_SUPPLIER[] = {
    {"s_suppkey", AIGEN_RAW_I32},
    {"s_name", AIGEN_RAW_STR},
    {"s_nationkey", AIGEN_RAW_I32},
};
static const aigen_raw_column Q21_NATION[] = {
    {"n_nationkey", AIGEN_RAW_I32},
    {"n_name", AIGEN_RAW_STR},
};

typedef struct {
  const char *name;
  uint64_t numwait;
} q21_result;

static int q21_compare(const void *left, const void *right) {
  const q21_result *a = left;
  const q21_result *b = right;
  if (a->numwait != b->numwait)
    return a->numwait > b->numwait ? -1 : 1;
  return strcmp(a->name, b->name);
}

static int run_q21(const char *directory, const char *out_path,
                   uint64_t *answer_rows, char *error, size_t capacity) {
  char path[4096];
  aigen_raw_table *lineitem = NULL, *orders = NULL;
  aigen_raw_table *supplier = NULL, *nation = NULL;
  uint8_t *saudi = NULL;
  const char **supplier_name = NULL;
  uint32_t *f_orders = NULL;
  uint16_t *first_supplier = NULL, *late_supplier = NULL;
  uint32_t *late_rows = NULL;
  uint8_t *flags = NULL;
  uint64_t *wait = NULL;
  q21_result *results = NULL;
  int ok = 0;

  if (!raw_path(path, sizeof(path), directory, "nation") ||
      !aigen_raw_open(path, Q21_NATION, 2, &nation, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "supplier") ||
      !aigen_raw_open(path, Q21_SUPPLIER, 3, &supplier, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "orders") ||
      !aigen_raw_open(path, Q21_ORDERS, 2, &orders, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "lineitem") ||
      !aigen_raw_open(path, Q21_LINEITEM, 4, &lineitem, error, capacity))
    goto done;

  const int32_t *nation_keys = aigen_raw_i32(nation, 0);
  const char *const *nation_names = aigen_raw_str(nation, 1);
  uint64_t nation_rows = aigen_raw_rows(nation);
  int32_t saudi_nation = -1;
  for (uint64_t row = 0; row < nation_rows; ++row)
    if (!strcmp(nation_names[row], "SAUDI ARABIA"))
      saudi_nation = nation_keys[row];
  if (saudi_nation < 0) {
    snprintf(error, capacity, "q21: SAUDI ARABIA not found");
    goto done;
  }

  const int32_t *supplier_keys = aigen_raw_i32(supplier, 0);
  const char *const *supplier_names = aigen_raw_str(supplier, 1);
  const int32_t *supplier_nations = aigen_raw_i32(supplier, 2);
  uint64_t supplier_rows = aigen_raw_rows(supplier);
  uint32_t max_supplier = 0;
  for (uint64_t row = 0; row < supplier_rows; ++row) {
    if (supplier_keys[row] <= 0 || supplier_keys[row] > 65535) {
      snprintf(error, capacity, "q21: supplier key outside source contract");
      goto done;
    }
    if ((uint32_t)supplier_keys[row] > max_supplier)
      max_supplier = (uint32_t)supplier_keys[row];
  }
  saudi = calloc((size_t)max_supplier + 1, 1);
  supplier_name = calloc((size_t)max_supplier + 1, sizeof(*supplier_name));
  if (!saudi || !supplier_name) {
    snprintf(error, capacity, "q21: allocation failed");
    goto done;
  }
  for (uint64_t row = 0; row < supplier_rows; ++row) {
    uint32_t key = (uint32_t)supplier_keys[row];
    supplier_name[key] = supplier_names[row];
    if (supplier_nations[row] == saudi_nation)
      saudi[key] = 1;
  }

  const int32_t *order_keys = aigen_raw_i32(orders, 0);
  const char *const *order_status = aigen_raw_str(orders, 1);
  uint64_t order_rows = aigen_raw_rows(orders);
  f_orders = malloc((size_t)order_rows * sizeof(*f_orders));
  if (!f_orders) {
    snprintf(error, capacity, "q21: allocation failed");
    goto done;
  }
  uint64_t f_count = 0;
  uint32_t max_order = 0;
  for (uint64_t row = 0; row < order_rows; ++row) {
    uint32_t key = (uint32_t)order_keys[row];
    if (order_keys[row] <= 0) {
      snprintf(error, capacity, "q21: order key outside source contract");
      goto done;
    }
    if (key > max_order)
      max_order = key;
    if (order_status[row][0] == 'F')
      f_orders[f_count++] = key;
  }

  const int32_t *line_orders = aigen_raw_i32(lineitem, 0);
  const int32_t *line_suppliers = aigen_raw_i32(lineitem, 1);
  const int32_t *line_commit = aigen_raw_date(lineitem, 2);
  const int32_t *line_receipt = aigen_raw_date(lineitem, 3);
  uint64_t line_rows = aigen_raw_rows(lineitem);
  first_supplier = calloc((size_t)max_order + 1, sizeof(*first_supplier));
  late_supplier = calloc((size_t)max_order + 1, sizeof(*late_supplier));
  late_rows = calloc((size_t)max_order + 1, sizeof(*late_rows));
  flags = calloc((size_t)max_order + 1, 1);
  wait = calloc((size_t)max_supplier + 1, sizeof(*wait));
  if (!first_supplier || !late_supplier || !late_rows || !flags || !wait) {
    snprintf(error, capacity, "q21: allocation failed");
    goto done;
  }
  for (uint64_t row = 0; row < line_rows; ++row) {
    if (line_orders[row] <= 0 || line_suppliers[row] <= 0 ||
        (uint32_t)line_orders[row] > max_order) {
      snprintf(error, capacity, "q21: lineitem key outside source contract");
      goto done;
    }
    uint32_t order = (uint32_t)line_orders[row];
    uint16_t supp = (uint16_t)line_suppliers[row];
    if (first_supplier[order] == 0)
      first_supplier[order] = supp;
    else if (first_supplier[order] != supp)
      flags[order] |= 1u;
    if (line_receipt[row] > line_commit[row]) {
      if (late_supplier[order] == 0)
        late_supplier[order] = supp;
      else if (late_supplier[order] != supp)
        flags[order] |= 2u;
      late_rows[order]++;
    }
  }
  for (uint64_t index = 0; index < f_count; ++index) {
    uint32_t order = f_orders[index];
    uint16_t supp = late_supplier[order];
    if ((flags[order] & 1u) && supp != 0 && !(flags[order] & 2u) &&
        supp <= max_supplier && saudi[supp])
      wait[supp] += late_rows[order];
  }
  results = malloc(((size_t)max_supplier + 1) * sizeof(*results));
  if (!results) {
    snprintf(error, capacity, "q21: allocation failed");
    goto done;
  }
  uint64_t result_count = 0;
  for (uint32_t supp = 1; supp <= max_supplier; ++supp)
    if (wait[supp] && supplier_name[supp])
      results[result_count++] = (q21_result){supplier_name[supp], wait[supp]};
  qsort(results, (size_t)result_count, sizeof(*results), q21_compare);
  uint64_t emit = result_count > 100 ? 100 : result_count;

  aigen_tsv_sink sink;
  if (!aigen_tsv_sink_open(&sink, out_path, error, capacity))
    goto done;
  int written = 1;
  for (uint64_t index = 0; index < emit; ++index)
    if (!aigen_tsv_sink_str(&sink, results[index].name) ||
        !aigen_tsv_sink_i64(&sink, (int64_t)results[index].numwait) ||
        !aigen_tsv_sink_end_row(&sink)) {
      written = 0;
      break;
    }
  if (!aigen_tsv_sink_close(&sink, error, capacity) || !written)
    goto done;
  *answer_rows = emit;
  ok = 1;

done:
  free(results);
  free(wait);
  free(flags);
  free(late_rows);
  free(late_supplier);
  free(first_supplier);
  free(f_orders);
  free(supplier_name);
  free(saudi);
  aigen_raw_close(lineitem);
  aigen_raw_close(orders);
  aigen_raw_close(supplier);
  aigen_raw_close(nation);
  return ok;
}

static const aigen_raw_column Q20_PART[] = {
    {"p_partkey", AIGEN_RAW_I32},
    {"p_name", AIGEN_RAW_STR},
};
static const aigen_raw_column Q20_SUPPLIER[] = {
    {"s_suppkey", AIGEN_RAW_I32},
    {"s_name", AIGEN_RAW_STR},
    {"s_address", AIGEN_RAW_STR},
    {"s_nationkey", AIGEN_RAW_I32},
};
static const aigen_raw_column Q20_NATION[] = {
    {"n_nationkey", AIGEN_RAW_I32},
    {"n_name", AIGEN_RAW_STR},
};
static const aigen_raw_column Q20_PARTSUPP[] = {
    {"ps_partkey", AIGEN_RAW_I32},
    {"ps_suppkey", AIGEN_RAW_I32},
    {"ps_availqty", AIGEN_RAW_I32},
};
static const aigen_raw_column Q20_LINEITEM[] = {
    {"l_partkey", AIGEN_RAW_I32},
    {"l_suppkey", AIGEN_RAW_I32},
    {"l_shipdate", AIGEN_RAW_DATE},
    {"l_quantity", AIGEN_RAW_DEC2},
};

typedef struct {
  uint32_t partkey;
  uint32_t suppkey;
  int32_t availqty;
  int32_t seen;
  int64_t qty_sum;
} q20_pair;

static int q20_pair_compare(const void *left, const void *right) {
  const q20_pair *a = left;
  const q20_pair *b = right;
  if (a->partkey != b->partkey)
    return a->partkey < b->partkey ? -1 : 1;
  if (a->suppkey != b->suppkey)
    return a->suppkey < b->suppkey ? -1 : 1;
  return 0;
}

static int q20_find_pair(const q20_pair *pairs, size_t count, uint32_t part,
                         uint32_t supp, size_t *index) {
  size_t low = 0, high = count;
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (pairs[middle].partkey < part ||
        (pairs[middle].partkey == part && pairs[middle].suppkey < supp))
      low = middle + 1;
    else
      high = middle;
  }
  if (low < count && pairs[low].partkey == part &&
      pairs[low].suppkey == supp) {
    *index = low;
    return 1;
  }
  return 0;
}

typedef struct {
  const char *name;
  const char *address;
} q20_result;

static int q20_compare(const void *left, const void *right) {
  const q20_result *a = left;
  const q20_result *b = right;
  return strcmp(a->name, b->name);
}

static int run_q20(const char *directory, const char *out_path,
                   uint64_t *answer_rows, char *error, size_t capacity) {
  char path[4096];
  aigen_raw_table *part = NULL, *supplier = NULL, *nation = NULL;
  aigen_raw_table *partsupp = NULL, *lineitem = NULL;
  uint8_t *forest = NULL, *canada = NULL, *qualifies = NULL;
  const char **supplier_name = NULL, **supplier_address = NULL;
  q20_pair *pairs = NULL;
  q20_result *results = NULL;
  int ok = 0;

  if (!raw_path(path, sizeof(path), directory, "nation") ||
      !aigen_raw_open(path, Q20_NATION, 2, &nation, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "supplier") ||
      !aigen_raw_open(path, Q20_SUPPLIER, 4, &supplier, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "part") ||
      !aigen_raw_open(path, Q20_PART, 2, &part, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "partsupp") ||
      !aigen_raw_open(path, Q20_PARTSUPP, 3, &partsupp, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "lineitem") ||
      !aigen_raw_open(path, Q20_LINEITEM, 4, &lineitem, error, capacity))
    goto done;

  const int32_t *nation_keys = aigen_raw_i32(nation, 0);
  const char *const *nation_names = aigen_raw_str(nation, 1);
  uint64_t nation_rows = aigen_raw_rows(nation);
  int32_t canada_nation = -1;
  for (uint64_t row = 0; row < nation_rows; ++row)
    if (!strcmp(nation_names[row], "CANADA"))
      canada_nation = nation_keys[row];
  if (canada_nation < 0) {
    snprintf(error, capacity, "q20: CANADA not found");
    goto done;
  }

  const int32_t *supplier_keys = aigen_raw_i32(supplier, 0);
  const char *const *supplier_names = aigen_raw_str(supplier, 1);
  const char *const *supplier_addresses = aigen_raw_str(supplier, 2);
  const int32_t *supplier_nations = aigen_raw_i32(supplier, 3);
  uint64_t supplier_rows = aigen_raw_rows(supplier);
  uint32_t max_supplier = 0;
  for (uint64_t row = 0; row < supplier_rows; ++row) {
    if (supplier_keys[row] <= 0) {
      snprintf(error, capacity, "q20: supplier key outside source contract");
      goto done;
    }
    if ((uint32_t)supplier_keys[row] > max_supplier)
      max_supplier = (uint32_t)supplier_keys[row];
  }
  canada = calloc((size_t)max_supplier + 1, 1);
  qualifies = calloc((size_t)max_supplier + 1, 1);
  supplier_name = calloc((size_t)max_supplier + 1, sizeof(*supplier_name));
  supplier_address =
      calloc((size_t)max_supplier + 1, sizeof(*supplier_address));
  if (!canada || !qualifies || !supplier_name || !supplier_address) {
    snprintf(error, capacity, "q20: allocation failed");
    goto done;
  }
  for (uint64_t row = 0; row < supplier_rows; ++row) {
    uint32_t key = (uint32_t)supplier_keys[row];
    supplier_name[key] = supplier_names[row];
    supplier_address[key] = supplier_addresses[row];
    if (supplier_nations[row] == canada_nation)
      canada[key] = 1;
  }

  const int32_t *part_keys = aigen_raw_i32(part, 0);
  const char *const *part_names = aigen_raw_str(part, 1);
  uint64_t part_rows = aigen_raw_rows(part);
  uint32_t max_part = 0;
  for (uint64_t row = 0; row < part_rows; ++row) {
    if (part_keys[row] <= 0) {
      snprintf(error, capacity, "q20: part key outside source contract");
      goto done;
    }
    if ((uint32_t)part_keys[row] > max_part)
      max_part = (uint32_t)part_keys[row];
  }
  forest = calloc((size_t)max_part + 1, 1);
  if (!forest) {
    snprintf(error, capacity, "q20: allocation failed");
    goto done;
  }
  for (uint64_t row = 0; row < part_rows; ++row)
    if (!strncmp(part_names[row], "forest", 6))
      forest[part_keys[row]] = 1;

  const int32_t *ps_parts = aigen_raw_i32(partsupp, 0);
  const int32_t *ps_supps = aigen_raw_i32(partsupp, 1);
  const int32_t *ps_avails = aigen_raw_i32(partsupp, 2);
  uint64_t partsupp_rows = aigen_raw_rows(partsupp);
  uint64_t pair_count = 0;
  pairs = malloc((size_t)partsupp_rows * sizeof(*pairs));
  if (!pairs) {
    snprintf(error, capacity, "q20: allocation failed");
    goto done;
  }
  for (uint64_t row = 0; row < partsupp_rows; ++row) {
    int32_t partkey = ps_parts[row];
    int32_t suppkey = ps_supps[row];
    if (partkey <= 0 || suppkey <= 0 || (uint32_t)partkey > max_part ||
        (uint32_t)suppkey > max_supplier)
      continue;
    if (forest[partkey] && canada[suppkey])
      pairs[pair_count++] = (q20_pair){(uint32_t)partkey,
                                       (uint32_t)suppkey, ps_avails[row], 0,
                                       0};
  }
  qsort(pairs, (size_t)pair_count, sizeof(*pairs), q20_pair_compare);

  const int32_t *line_parts = aigen_raw_i32(lineitem, 0);
  const int32_t *line_supps = aigen_raw_i32(lineitem, 1);
  const int32_t *line_shipdates = aigen_raw_date(lineitem, 2);
  const int64_t *line_quantities = aigen_raw_dec2(lineitem, 3);
  uint64_t line_rows = aigen_raw_rows(lineitem);
  int32_t start_day = days_from_civil(1994, 1, 1);
  int32_t end_day = days_from_civil(1995, 1, 1);
  for (uint64_t row = 0; row < line_rows; ++row) {
    if (line_shipdates[row] < start_day || line_shipdates[row] >= end_day)
      continue;
    if (line_parts[row] <= 0 || line_supps[row] <= 0)
      continue;
    size_t index = 0;
    if (q20_find_pair(pairs, (size_t)pair_count, (uint32_t)line_parts[row],
                      (uint32_t)line_supps[row], &index)) {
      pairs[index].seen = 1;
      pairs[index].qty_sum += line_quantities[row];
    }
  }
  for (uint64_t index = 0; index < pair_count; ++index) {
    q20_pair *pair = &pairs[index];
    if (pair->seen && (int64_t)pair->availqty * 200 > pair->qty_sum)
      qualifies[pair->suppkey] = 1;
  }
  results = malloc(((size_t)max_supplier + 1) * sizeof(*results));
  if (!results) {
    snprintf(error, capacity, "q20: allocation failed");
    goto done;
  }
  uint64_t result_count = 0;
  for (uint32_t supp = 1; supp <= max_supplier; ++supp)
    if (canada[supp] && qualifies[supp] && supplier_name[supp])
      results[result_count++] =
          (q20_result){supplier_name[supp], supplier_address[supp]};
  qsort(results, (size_t)result_count, sizeof(*results), q20_compare);

  aigen_tsv_sink sink;
  if (!aigen_tsv_sink_open(&sink, out_path, error, capacity))
    goto done;
  int written = 1;
  for (uint64_t index = 0; index < result_count; ++index)
    if (!aigen_tsv_sink_str(&sink, results[index].name) ||
        !aigen_tsv_sink_str(&sink, results[index].address) ||
        !aigen_tsv_sink_end_row(&sink)) {
      written = 0;
      break;
    }
  if (!aigen_tsv_sink_close(&sink, error, capacity) || !written)
    goto done;
  *answer_rows = result_count;
  ok = 1;

done:
  free(results);
  free(pairs);
  free(supplier_address);
  free(supplier_name);
  free(forest);
  free(qualifies);
  free(canada);
  aigen_raw_close(lineitem);
  aigen_raw_close(partsupp);
  aigen_raw_close(part);
  aigen_raw_close(supplier);
  aigen_raw_close(nation);
  return ok;
}

static const aigen_raw_column Q2_PART[] = {
    {"p_partkey", AIGEN_RAW_I32},
    {"p_size", AIGEN_RAW_I32},
    {"p_type", AIGEN_RAW_STR},
    {"p_mfgr", AIGEN_RAW_STR},
};
static const aigen_raw_column Q2_SUPPLIER[] = {
    {"s_suppkey", AIGEN_RAW_I32},
    {"s_name", AIGEN_RAW_STR},
    {"s_address", AIGEN_RAW_STR},
    {"s_nationkey", AIGEN_RAW_I32},
    {"s_phone", AIGEN_RAW_STR},
    {"s_acctbal", AIGEN_RAW_DEC2},
    {"s_comment", AIGEN_RAW_STR},
};
static const aigen_raw_column Q2_NATION[] = {
    {"n_nationkey", AIGEN_RAW_I32},
    {"n_name", AIGEN_RAW_STR},
    {"n_regionkey", AIGEN_RAW_I32},
};
static const aigen_raw_column Q2_REGION[] = {
    {"r_regionkey", AIGEN_RAW_I32},
    {"r_name", AIGEN_RAW_STR},
};
static const aigen_raw_column Q2_PARTSUPP[] = {
    {"ps_partkey", AIGEN_RAW_I32},
    {"ps_suppkey", AIGEN_RAW_I32},
    {"ps_supplycost", AIGEN_RAW_DEC2},
};

typedef struct {
  int64_t acctbal;
  const char *name;
  const char *nation;
  uint32_t partkey;
  const char *mfgr;
  const char *address;
  const char *phone;
  const char *comment;
} q2_result;

static int q2_compare(const void *left, const void *right) {
  const q2_result *a = left;
  const q2_result *b = right;
  if (a->acctbal != b->acctbal)
    return a->acctbal > b->acctbal ? -1 : 1;
  int by_nation = strcmp(a->nation, b->nation);
  if (by_nation)
    return by_nation;
  int by_name = strcmp(a->name, b->name);
  if (by_name)
    return by_name;
  if (a->partkey != b->partkey)
    return a->partkey < b->partkey ? -1 : 1;
  return 0;
}

static int run_q2(const char *directory, const char *out_path,
                  uint64_t *answer_rows, char *error, size_t capacity) {
  char path[4096];
  aigen_raw_table *part = NULL, *supplier = NULL, *nation = NULL;
  aigen_raw_table *region = NULL, *partsupp = NULL;
  uint8_t *nation_europe = NULL, *supplier_europe = NULL, *part_ok = NULL;
  const char **nation_name = NULL, **part_mfgr = NULL;
  q2_result *suppliers = NULL, *candidates = NULL;
  int64_t *mincost = NULL;
  int ok = 0;

  if (!raw_path(path, sizeof(path), directory, "region") ||
      !aigen_raw_open(path, Q2_REGION, 2, &region, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "nation") ||
      !aigen_raw_open(path, Q2_NATION, 3, &nation, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "supplier") ||
      !aigen_raw_open(path, Q2_SUPPLIER, 7, &supplier, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "part") ||
      !aigen_raw_open(path, Q2_PART, 4, &part, error, capacity))
    goto done;
  if (!raw_path(path, sizeof(path), directory, "partsupp") ||
      !aigen_raw_open(path, Q2_PARTSUPP, 3, &partsupp, error, capacity))
    goto done;

  const int32_t *region_keys = aigen_raw_i32(region, 0);
  const char *const *region_names = aigen_raw_str(region, 1);
  uint64_t region_rows = aigen_raw_rows(region);
  int32_t europe_region = -1;
  for (uint64_t row = 0; row < region_rows; ++row)
    if (!strcmp(region_names[row], "EUROPE"))
      europe_region = region_keys[row];
  if (europe_region < 0) {
    snprintf(error, capacity, "q2: EUROPE not found");
    goto done;
  }

  const int32_t *nation_keys = aigen_raw_i32(nation, 0);
  const char *const *nation_names = aigen_raw_str(nation, 1);
  const int32_t *nation_regions = aigen_raw_i32(nation, 2);
  uint64_t nation_rows = aigen_raw_rows(nation);
  uint32_t max_nation = 0;
  for (uint64_t row = 0; row < nation_rows; ++row) {
    if (nation_keys[row] < 0) {
      snprintf(error, capacity, "q2: nation key outside source contract");
      goto done;
    }
    if ((uint32_t)nation_keys[row] > max_nation)
      max_nation = (uint32_t)nation_keys[row];
  }
  nation_europe = calloc((size_t)max_nation + 1, 1);
  nation_name = calloc((size_t)max_nation + 1, sizeof(*nation_name));
  if (!nation_europe || !nation_name) {
    snprintf(error, capacity, "q2: allocation failed");
    goto done;
  }
  for (uint64_t row = 0; row < nation_rows; ++row) {
    uint32_t key = (uint32_t)nation_keys[row];
    nation_name[key] = nation_names[row];
    if (nation_regions[row] == europe_region)
      nation_europe[key] = 1;
  }

  const int32_t *supplier_keys = aigen_raw_i32(supplier, 0);
  const char *const *supplier_names = aigen_raw_str(supplier, 1);
  const char *const *supplier_addresses = aigen_raw_str(supplier, 2);
  const int32_t *supplier_nations = aigen_raw_i32(supplier, 3);
  const char *const *supplier_phones = aigen_raw_str(supplier, 4);
  const int64_t *supplier_acctbals = aigen_raw_dec2(supplier, 5);
  const char *const *supplier_comments = aigen_raw_str(supplier, 6);
  uint64_t supplier_rows = aigen_raw_rows(supplier);
  uint32_t max_supplier = 0;
  for (uint64_t row = 0; row < supplier_rows; ++row) {
    if (supplier_keys[row] <= 0) {
      snprintf(error, capacity, "q2: supplier key outside source contract");
      goto done;
    }
    if ((uint32_t)supplier_keys[row] > max_supplier)
      max_supplier = (uint32_t)supplier_keys[row];
  }
  supplier_europe = calloc((size_t)max_supplier + 1, 1);
  suppliers = calloc((size_t)max_supplier + 1, sizeof(*suppliers));
  if (!supplier_europe || !suppliers) {
    snprintf(error, capacity, "q2: allocation failed");
    goto done;
  }
  for (uint64_t row = 0; row < supplier_rows; ++row) {
    uint32_t key = (uint32_t)supplier_keys[row];
    uint32_t nationkey = (uint32_t)supplier_nations[row];
    if (nationkey > max_nation)
      continue;
    suppliers[key].name = supplier_names[row];
    suppliers[key].address = supplier_addresses[row];
    suppliers[key].phone = supplier_phones[row];
    suppliers[key].acctbal = supplier_acctbals[row];
    suppliers[key].comment = supplier_comments[row];
    if (nation_europe[nationkey]) {
      supplier_europe[key] = 1;
      suppliers[key].nation = nation_name[nationkey];
    }
  }

  const int32_t *part_keys = aigen_raw_i32(part, 0);
  const int32_t *part_sizes = aigen_raw_i32(part, 1);
  const char *const *part_types = aigen_raw_str(part, 2);
  const char *const *part_mfgrs = aigen_raw_str(part, 3);
  uint64_t part_rows = aigen_raw_rows(part);
  uint32_t max_part = 0;
  for (uint64_t row = 0; row < part_rows; ++row) {
    if (part_keys[row] <= 0) {
      snprintf(error, capacity, "q2: part key outside source contract");
      goto done;
    }
    if ((uint32_t)part_keys[row] > max_part)
      max_part = (uint32_t)part_keys[row];
  }
  part_ok = calloc((size_t)max_part + 1, 1);
  part_mfgr = calloc((size_t)max_part + 1, sizeof(*part_mfgr));
  mincost = malloc(((size_t)max_part + 1) * sizeof(*mincost));
  if (!part_ok || !part_mfgr || !mincost) {
    snprintf(error, capacity, "q2: allocation failed");
    goto done;
  }
  for (uint64_t key = 0; key <= max_part; ++key)
    mincost[key] = INT64_MAX;
  for (uint64_t row = 0; row < part_rows; ++row) {
    size_t length = strlen(part_types[row]);
    if (part_sizes[row] == 15 && length >= 5 &&
        !memcmp(part_types[row] + length - 5, "BRASS", 5)) {
      part_ok[part_keys[row]] = 1;
      part_mfgr[part_keys[row]] = part_mfgrs[row];
    }
  }

  const int32_t *ps_parts = aigen_raw_i32(partsupp, 0);
  const int32_t *ps_supps = aigen_raw_i32(partsupp, 1);
  const int64_t *ps_costs = aigen_raw_dec2(partsupp, 2);
  uint64_t partsupp_rows = aigen_raw_rows(partsupp);
  for (uint64_t row = 0; row < partsupp_rows; ++row) {
    int32_t partkey = ps_parts[row];
    int32_t suppkey = ps_supps[row];
    if (partkey <= 0 || suppkey <= 0 || (uint32_t)partkey > max_part ||
        (uint32_t)suppkey > max_supplier)
      continue;
    if (!part_ok[partkey] || !supplier_europe[suppkey])
      continue;
    if (ps_costs[row] < mincost[partkey])
      mincost[partkey] = ps_costs[row];
  }
  candidates = malloc((size_t)partsupp_rows * sizeof(*candidates));
  if (!candidates) {
    snprintf(error, capacity, "q2: allocation failed");
    goto done;
  }
  uint64_t candidate_count = 0;
  for (uint64_t row = 0; row < partsupp_rows; ++row) {
    int32_t partkey = ps_parts[row];
    int32_t suppkey = ps_supps[row];
    if (partkey <= 0 || suppkey <= 0 || (uint32_t)partkey > max_part ||
        (uint32_t)suppkey > max_supplier)
      continue;
    if (!part_ok[partkey] || !supplier_europe[suppkey] ||
        ps_costs[row] != mincost[partkey])
      continue;
    q2_result *supplier = &suppliers[suppkey];
    candidates[candidate_count++] = (q2_result){
        supplier->acctbal, supplier->name, supplier->nation,
        (uint32_t)partkey, part_mfgr[partkey], supplier->address,
        supplier->phone, supplier->comment};
  }
  qsort(candidates, (size_t)candidate_count, sizeof(*candidates), q2_compare);
  uint64_t emit = candidate_count > 100 ? 100 : candidate_count;

  aigen_tsv_sink sink;
  if (!aigen_tsv_sink_open(&sink, out_path, error, capacity))
    goto done;
  int written = 1;
  for (uint64_t index = 0; index < emit; ++index) {
    q2_result *row = &candidates[index];
    if (!aigen_tsv_sink_dec2(&sink, row->acctbal) ||
        !aigen_tsv_sink_str(&sink, row->name) ||
        !aigen_tsv_sink_str(&sink, row->nation) ||
        !aigen_tsv_sink_i64(&sink, (int64_t)row->partkey) ||
        !aigen_tsv_sink_str(&sink, row->mfgr) ||
        !aigen_tsv_sink_str(&sink, row->address) ||
        !aigen_tsv_sink_str(&sink, row->phone) ||
        !aigen_tsv_sink_str(&sink, row->comment) ||
        !aigen_tsv_sink_end_row(&sink)) {
      written = 0;
      break;
    }
  }
  if (!aigen_tsv_sink_close(&sink, error, capacity) || !written)
    goto done;
  *answer_rows = emit;
  ok = 1;

done:
  free(candidates);
  free(suppliers);
  free(mincost);
  free(part_mfgr);
  free(part_ok);
  free(supplier_europe);
  free(nation_name);
  free(nation_europe);
  aigen_raw_close(partsupp);
  aigen_raw_close(part);
  aigen_raw_close(supplier);
  aigen_raw_close(nation);
  aigen_raw_close(region);
  return ok;
}

int main(int argc, char **argv) {
  if (argc != 4) {
    fprintf(stderr,
            "usage: aigen_fair_bench RAW_DIR q2|q20|q21 OUT.tsv\n");
    return 2;
  }
  char error[512] = "";
  uint64_t rows = 0;
  uint64_t started = now_ns();
  int ok = 0;
  if (!strcmp(argv[2], "q21"))
    ok = run_q21(argv[1], argv[3], &rows, error, sizeof(error));
  else if (!strcmp(argv[2], "q20"))
    ok = run_q20(argv[1], argv[3], &rows, error, sizeof(error));
  else if (!strcmp(argv[2], "q2"))
    ok = run_q2(argv[1], argv[3], &rows, error, sizeof(error));
  else
    snprintf(error, sizeof(error), "unknown query %s", argv[2]);
  uint64_t elapsed = now_ns() - started;
  if (!ok) {
    fprintf(stderr, "%s\n", error[0] ? error : "fair bench failed");
    return 1;
  }
  printf("{\"query\":\"%s\",\"answer_rows\":%" PRIu64
         ",\"elapsed_ns\":%" PRIu64 "}\n",
         argv[2], rows, elapsed);
  return 0;
}
