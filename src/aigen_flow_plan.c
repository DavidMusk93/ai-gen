#include "aigen_flow.h"
#include <stdio.h>
#include <string.h>

static int bad(char *error, size_t cap, const char *reason) {
  snprintf(error, cap, "flow admission: %s", reason);
  return 0;
}
static int expression_range(const aigen_flow_node *n, unsigned index,
                            const aigen_flow_data *d, aigen_flow_range *r) {
  if (n->op == FLOW_CONST) {
    r[index] = (aigen_flow_range){n->value, n->value};
    return 1;
  }
  if (n->op == FLOW_COLUMN) {
    if (n->a >= AIGEN_FLOW_COLUMNS)
      return 0;
    r[index] = d->range[n->a];
    return 1;
  }
  if (n->a >= index || n->b >= index)
    return 0;
  aigen_flow_range a = r[n->a], b = r[n->b];
  switch (n->op) {
  case FLOW_ADD:
    if (a.max > UINT64_MAX - b.max)
      return 0;
    r[index] = (aigen_flow_range){a.min + b.min, a.max + b.max};
    return 1;
  case FLOW_SUB:
    if (a.min < b.max)
      return 0;
    r[index] = (aigen_flow_range){a.min - b.max, a.max - b.min};
    return 1;
  case FLOW_MUL:
    if (b.max && a.max > UINT64_MAX / b.max)
      return 0;
    r[index] = (aigen_flow_range){a.min * b.min, a.max * b.max};
    return 1;
  default:
    return 0;
  }
}

static int flow_admit_impl(const aigen_flow_plan *p,
                           const aigen_flow_data *d,
                           const aigen_flow_layout *layout, char *error,
                           size_t cap) {
  if (!p || !d || !p->nodes || p->nodes > AIGEN_FLOW_NODES || !p->sums ||
      p->sums > AIGEN_FLOW_SUMS || p->predicates > 8 || p->group_columns > 2 ||
      p->means > AIGEN_FLOW_MEANS)
    return bad(error, cap, "invalid plan shape");
  if (layout) {
    for (unsigned c = 0; c < AIGEN_FLOW_COLUMNS; ++c)
      if (layout->width[c] != 1 && layout->width[c] != 2 &&
          layout->width[c] != 4 && layout->width[c] != 8)
        return bad(error, cap, "invalid column layout width");
  }
  aigen_flow_range r[AIGEN_FLOW_NODES];
  for (unsigned c = 0; c < AIGEN_FLOW_COLUMNS; ++c) {
    uint64_t domain =
        layout ? layout->domain_max[c] : aigen_flow_domain_max[c];
    if (d->range[c].min > d->range[c].max ||
        d->range[c].max > domain || (d->rows && !d->column[c]))
      return bad(error, cap, "invalid column bounds or missing storage");
  }
  for (unsigned i = 0; i < p->nodes; ++i)
    if (!expression_range(&p->node[i], i, d, r))
      return bad(error, cap,
                 "invalid DAG, unsigned subtraction or expression overflow");
  for (unsigned i = 0; i < p->sums; ++i) {
    if (p->sum[i] >= p->nodes)
      return bad(error, cap, "invalid sum node");
    uint64_t hi = r[p->sum[i]].max;
    if (hi && d->rows > UINT64_MAX / hi)
      return bad(error, cap, "whole-input sum overflow");
  }
  for (unsigned i = 0; i < p->predicates; ++i)
    if (p->predicate[i].node >= p->nodes || p->predicate[i].cmp > FLOW_GE ||
        p->predicate[i].cmp < FLOW_LT)
      return bad(error, cap, "invalid predicate");
  unsigned groups = 1;
  for (unsigned i = 0; i < p->group_columns; ++i) {
    unsigned c = p->group_column[i], domain = p->group_domain[i];
    if (c >= AIGEN_FLOW_COLUMNS || !domain || domain > AIGEN_FLOW_GROUPS ||
        groups > AIGEN_FLOW_GROUPS / domain || d->range[c].max >= domain)
      return bad(error, cap, "group outside fixed domain");
    groups *= domain;
  }
  if (p->groups != groups)
    return bad(error, cap, "group radix product mismatch");
  for (unsigned i = 0; i < p->means; ++i)
    if (p->mean[i].sum >= p->sums || p->mean[i].count >= p->sums ||
        !p->mean[i].scale)
      return bad(error, cap, "invalid mean reduction");
  if (cap)
    error[0] = 0;
  return 1;
}

int aigen_flow_admit(const aigen_flow_plan *p, const aigen_flow_data *d,
                     char *error, size_t cap) {
  return flow_admit_impl(p, d, NULL, error, cap);
}

int aigen_flow_admit_layout(const aigen_flow_plan *p,
                            const aigen_flow_data *d,
                            const aigen_flow_layout *layout, char *error,
                            size_t cap) {
  return flow_admit_impl(p, d, layout, error, cap);
}

/* Only examples declare query formulas. The generator consumes generic nodes.
 */
aigen_flow_plan aigen_flow_q1(void) {
  aigen_flow_plan p = {0};
  p.nodes = 13;
  p.predicates = 1;
  p.sums = 6;
  p.groups = 6;
  p.group_columns = 2;
  p.group_column[0] = 5;
  p.group_column[1] = 6;
  p.group_domain[0] = 3;
  p.group_domain[1] = 2;
  p.means = 3;
  for (unsigned c = 0; c < 5; ++c)
    p.node[c] = (aigen_flow_node){FLOW_COLUMN, c, 0, 0};
  p.node[5] = (aigen_flow_node){FLOW_CONST, 0, 0, 100};
  p.node[6] = (aigen_flow_node){FLOW_SUB, 5, 2, 0};
  p.node[7] = (aigen_flow_node){FLOW_MUL, 3, 6, 0};
  p.node[8] = (aigen_flow_node){FLOW_ADD, 5, 4, 0};
  p.node[9] = (aigen_flow_node){FLOW_MUL, 7, 8, 0};
  p.node[10] = (aigen_flow_node){FLOW_CONST, 0, 0, 1};
  p.node[11] = (aigen_flow_node){FLOW_COLUMN, 5, 0, 0};
  p.node[12] = (aigen_flow_node){FLOW_COLUMN, 6, 0, 0};
  p.predicate[0] =
      (aigen_flow_pred){0, FLOW_LE, 10471}; /* 1998-09-02, epoch days. */
  const unsigned sums[] = {1, 3, 7, 9, 2, 10};
  memcpy(p.sum, sums, sizeof sums);
  p.mean[0] = (aigen_flow_mean){0, 5, 1};
  p.mean[1] = (aigen_flow_mean){1, 5, 100};
  p.mean[2] = (aigen_flow_mean){4, 5, 100};
  return p;
}

aigen_flow_plan aigen_flow_q6(void) {
  aigen_flow_plan p = {0};
  p.nodes = 6;
  p.sums = 2;
  p.groups = 1;
  p.predicates = 5;
  for (unsigned c = 0; c < 4; ++c)
    p.node[c] = (aigen_flow_node){FLOW_COLUMN, c, 0, 0};
  p.node[4] = (aigen_flow_node){FLOW_MUL, 3, 2, 0};
  p.node[5] = (aigen_flow_node){FLOW_CONST, 0, 0, 1};
  p.sum[0] = 4;
  p.sum[1] = 5;
  p.predicate[0] = (aigen_flow_pred){0, FLOW_GE, 8766};
  p.predicate[1] = (aigen_flow_pred){0, FLOW_LT, 9131};
  p.predicate[2] = (aigen_flow_pred){1, FLOW_LT, 24};
  p.predicate[3] = (aigen_flow_pred){2, FLOW_GE, 5};
  p.predicate[4] = (aigen_flow_pred){2, FLOW_LE, 7};
  return p;
}

aigen_flow_plan aigen_flow_q14(void) {
  aigen_flow_plan p = {0};
  p.nodes = 6;
  p.sums = 1;
  p.groups = 1;
  p.predicates = 2;
  p.node[0] = (aigen_flow_node){FLOW_COLUMN, 0, 0, 0}; /* shipdate */
  p.node[1] = (aigen_flow_node){FLOW_COLUMN, 2, 0, 0}; /* discount */
  p.node[2] = (aigen_flow_node){FLOW_COLUMN, 3, 0, 0}; /* price_cents */
  p.node[3] = (aigen_flow_node){FLOW_CONST, 0, 0, 100};
  p.node[4] = (aigen_flow_node){FLOW_SUB, 3, 1, 0};
  p.node[5] = (aigen_flow_node){FLOW_MUL, 2, 4, 0};
  p.sum[0] = 5;
  p.predicate[0] = (aigen_flow_pred){0, FLOW_GE, 9374};
  p.predicate[1] = (aigen_flow_pred){0, FLOW_LT, 9404};
  return p;
}

static int selected(const aigen_flow_plan *p, const uint64_t *v) {
  for (unsigned i = 0; i < p->predicates; ++i) {
    aigen_flow_pred q = p->predicate[i];
    uint64_t x = v[q.node];
    if ((q.cmp == FLOW_LT && x >= q.bound) ||
        (q.cmp == FLOW_LE && x > q.bound) || (q.cmp == FLOW_GE && x < q.bound))
      return 0;
  }
  return 1;
}

aigen_flow_result aigen_flow_reference(const aigen_flow_data *d,
                                       const aigen_flow_plan *p) {
  aigen_flow_result result = {0};
  for (uint64_t row = 0; row < d->rows; ++row) {
    uint64_t v[AIGEN_FLOW_NODES];
    for (unsigned i = 0; i < p->nodes; ++i) {
      aigen_flow_node n = p->node[i];
      switch (n.op) {
      case FLOW_CONST:
        v[i] = n.value;
        break;
      case FLOW_COLUMN:
        v[i] = aigen_flow_value(d, n.a, row);
        break;
      case FLOW_ADD:
        v[i] = v[n.a] + v[n.b];
        break;
      case FLOW_SUB:
        v[i] = v[n.a] - v[n.b];
        break;
      case FLOW_MUL:
        v[i] = v[n.a] * v[n.b];
        break;
      }
    }
    if (!selected(p, v))
      continue;
    unsigned group = 0;
    for (unsigned i = 0; i < p->group_columns; ++i)
      group = group * p->group_domain[i] +
              (unsigned)aigen_flow_value(d, p->group_column[i], row);
    for (unsigned i = 0; i < p->sums; ++i)
      result.sum[group][i] += v[p->sum[i]];
  }
  for (unsigned g = 0; g < p->groups; ++g)
    for (unsigned i = 0; i < p->means; ++i) {
      aigen_flow_mean m = p->mean[i];
      uint64_t count = result.sum[g][m.count];
      result.mean[g][i] =
          count
              ? ((double)result.sum[g][m.sum] / (double)count) / (double)m.scale
              : 0;
    }
  return result;
}

aigen_flow_result aigen_flow_run_layout(const aigen_flow_data *d,
                                        const aigen_flow_layout *layout,
                                        aigen_flow_fn aggregate,
                                        aigen_flow_fn finalize) {
  aigen_flow_io io = {0};
  for (uint64_t base = 0; base < d->rows; base += io.rows) {
    io.rows =
        d->rows - base < AIGEN_FLOW_BATCH ? d->rows - base : AIGEN_FLOW_BATCH;
    for (unsigned c = 0; c < AIGEN_FLOW_COLUMNS; ++c) {
      unsigned width =
          layout ? layout->width[c] : aigen_flow_width[c];
      io.input[c] = (const unsigned char *)d->column[c] + base * width;
    }
    aggregate(&io);
  }
  finalize(&io);
  return io.result;
}

aigen_flow_result aigen_flow_run(const aigen_flow_data *d,
                                 aigen_flow_fn aggregate,
                                 aigen_flow_fn finalize) {
  return aigen_flow_run_layout(d, NULL, aggregate, finalize);
}
