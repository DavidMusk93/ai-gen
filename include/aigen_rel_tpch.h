/* Declarative TPC-H relational plans over shared raw TSV mirrors. */
#ifndef AIGEN_REL_TPCH_H
#define AIGEN_REL_TPCH_H

#include "aigen_rel.h"

int aigen_rel_q2_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity);
int aigen_rel_q20_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q21_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q1_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity);
int aigen_rel_q3_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity);
int aigen_rel_q4_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity);
int aigen_rel_q6_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity);
int aigen_rel_q12_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q18_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q19_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q10_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q11_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q15_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q5_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity);
int aigen_rel_q7_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity);
int aigen_rel_q8_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity);
int aigen_rel_q9_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity);
int aigen_rel_q13_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q14_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q16_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q17_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);
int aigen_rel_q22_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity);

#endif
