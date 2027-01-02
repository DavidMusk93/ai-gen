# ai-gen: plan-driven code generation for data-flow kernels.
#
# Pure C. The generator, the oracle and the harness are C11; the only non-C
# dependency is jitkit's lane, which links libLLVM through LLVM's C API.
#
# Development correctness runs under Fil-C for every file that does not link
# LLVM (`make test-filc`); release objects are built by Zig's bundled Clang
# (`make release`). This mirrors jitkit's contract on purpose: the two
# repositories are developed with one toolchain story.

CC        ?= cc
ZIG       ?= zig
FILCC     ?= filcc
PYTHON    ?= python3

JITKIT_DIR ?= ../jitkit
LLVM_ROOT  ?=
LLVM_MAJOR := 14
LLVM_LIB   ?= $(firstword $(wildcard $(LLVM_ROOT)/lib/libLLVM-$(LLVM_MAJOR).so \
                                      $(LLVM_ROOT)/lib64/libLLVM-$(LLVM_MAJOR).so))

CFLAGS ?= -O3 -funroll-loops -pthread -g -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror
INC    := -Iinclude -I$(JITKIT_DIR)/include -isystem $(LLVM_ROOT)/include
LD     := $(LLVM_LIB) -L$(LLVM_ROOT)/lib -Wl,-rpath,$(LLVM_ROOT)/lib \
          $(JITKIT_DIR)/build/libjitkit.a -pthread

.PHONY: all check-env test verify test-filc test-asan test-fidx release-q6 release-flow release-parquet test-q6-tools test-flow-tools test-parquet-tools test-suite-tools corpus generate compare \
        autobench autoplan lint-public lint-docs hooks clean

all: build/aigen_bench build/aigen_join_bench build/aigen_q6_bench build/aigen_flow_bench build/aigen_parquet_bench build/aigen_parquet_write_bench

check-env:
	@test -n "$(LLVM_ROOT)" || { echo "set LLVM_ROOT=<llvm 14 with llvm-c headers>"; exit 2; }
	@test -f "$(LLVM_ROOT)/include/llvm-c/Core.h" || { echo "$(LLVM_ROOT) has no LLVM C headers"; exit 2; }
	@test -n "$(LLVM_LIB)" || { echo "$(LLVM_ROOT) has no libLLVM-$(LLVM_MAJOR).so"; exit 2; }
	@test -f "$(JITKIT_DIR)/build/libjitkit.a" || { \
	  echo "build the lane first: make -C $(JITKIT_DIR) LLVM_ROOT=$(LLVM_ROOT)"; exit 2; }

build:
	@mkdir -p build

build/aigen_data.o: src/aigen_data.c include/aigen.h | build
	$(CC) $(CFLAGS) -Iinclude -c $< -o $@

build/aigen_plan.o: src/aigen_plan.c include/aigen.h | build
	$(CC) $(CFLAGS) -Iinclude -c $< -o $@

build/aigen_codegen.o: src/aigen_codegen.c include/aigen.h include/aigen_codegen.h include/aigen_kernel.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/aigen_bench.o: src/aigen_bench.c include/aigen.h include/aigen_codegen.h include/aigen_kernel.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/aigen_join_policy.o: src/aigen_join_policy.c include/aigen_join_policy.h | build
	$(CC) $(CFLAGS) -Iinclude -c $< -o $@

build/aigen_q6.o: src/aigen_q6.c include/aigen_q6.h | build
	$(CC) $(CFLAGS) -Iinclude -c $< -o $@

build/aigen_q6_codegen.o: src/aigen_q6_codegen.c include/aigen_q6_codegen.h include/aigen_q6.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/aigen_q6_lane.o: src/aigen_q6_lane.c include/aigen_q6_lane.h include/aigen_q6_codegen.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/aigen_q6_bench.o: src/aigen_q6_bench.c include/aigen_q6_lane.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/test_q6.o: tests/test_q6.c include/aigen_q6.h | build
	$(CC) $(CFLAGS) -Iinclude -c $< -o $@

build/test_q6: build/test_q6.o build/aigen_q6.o
	$(CC) $^ -o $@

build/test_q6_kernel.o: tests/test_q6_kernel.c include/aigen_q6_lane.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/test_q6_kernel: build/test_q6_kernel.o build/aigen_q6_lane.o build/aigen_q6_codegen.o build/aigen_q6.o
	$(CC) $^ $(LD) -o $@

build/aigen_q6_bench: build/aigen_q6_bench.o build/aigen_q6_lane.o build/aigen_q6_codegen.o build/aigen_q6.o
	$(CC) $^ $(LD) -o $@

FLOW_CORE = src/aigen_flow_plan.c src/aigen_flow_data.c src/aigen_flow_alloc.c
FLOW_LANE = src/aigen_flow_lane.c src/aigen_flow_codegen.c
FLOW_HEADERS = $(wildcard include/aigen_flow*.h)

build/test_flow: tests/test_flow.c tests/flow_fixture.h $(FLOW_CORE) $(FLOW_HEADERS) | build
	$(CC) $(CFLAGS) -Iinclude tests/test_flow.c $(FLOW_CORE) -o $@

build/test_flow_alloc: tests/test_flow_alloc.c src/aigen_flow_alloc.c include/aigen_flow_alloc.h | build
	$(CC) $(CFLAGS) -Iinclude tests/test_flow_alloc.c src/aigen_flow_alloc.c -o $@

build/test_flow_kernel: tests/test_flow_kernel.c tests/flow_fixture.h $(FLOW_CORE) $(FLOW_LANE) $(FLOW_HEADERS) | build
	$(CC) $(CFLAGS) $(INC) tests/test_flow_kernel.c $(FLOW_CORE) $(FLOW_LANE) $(LD) -o $@

build/aigen_flow_bench: src/aigen_flow_bench.c include/aigen_region_perf.h $(FLOW_CORE) $(FLOW_LANE) $(FLOW_HEADERS) | build
	$(CC) $(CFLAGS) $(INC) src/aigen_flow_bench.c $(FLOW_CORE) $(FLOW_LANE) $(LD) -o $@

release-flow: check-env
	@mkdir -p build/release
	$(ZIG) cc -O3 -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
	  -ffile-prefix-map=$(CURDIR)=. $(INC) src/aigen_flow_bench.c $(FLOW_CORE) $(FLOW_LANE) $(LD) -o build/release/aigen_flow_bench

PARQUET_CORE = src/aigen_parquet.c src/aigen_parquet_plan.c
PARQUET_LANE = src/aigen_parquet_lane.c src/aigen_parquet_codegen.c
PARQUET_HEADERS = $(wildcard include/aigen_parquet*.h)

build/test_parquet: tests/test_parquet.c tests/parquet_fixture.h $(PARQUET_CORE) $(PARQUET_HEADERS) | build
	$(CC) $(CFLAGS) -Iinclude tests/test_parquet.c $(PARQUET_CORE) -o $@

build/test_parquet_kernel: tests/test_parquet_kernel.c tests/parquet_fixture.h $(PARQUET_CORE) $(PARQUET_LANE) $(FLOW_CORE) $(FLOW_LANE) $(PARQUET_HEADERS) $(FLOW_HEADERS) | build
	$(CC) $(CFLAGS) $(INC) tests/test_parquet_kernel.c $(PARQUET_CORE) $(PARQUET_LANE) $(FLOW_CORE) $(FLOW_LANE) $(LD) -o $@

build/aigen_parquet_bench: src/aigen_parquet_bench.c $(PARQUET_CORE) $(PARQUET_LANE) $(FLOW_CORE) $(FLOW_LANE) $(PARQUET_HEADERS) $(FLOW_HEADERS) | build
	$(CC) $(CFLAGS) $(INC) src/aigen_parquet_bench.c $(PARQUET_CORE) $(PARQUET_LANE) $(FLOW_CORE) $(FLOW_LANE) $(LD) -o $@

release-parquet: check-env
	@mkdir -p build/release
	$(ZIG) cc -O3 -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
	  -ffile-prefix-map=$(CURDIR)=. $(INC) src/aigen_parquet_bench.c $(PARQUET_CORE) $(PARQUET_LANE) $(FLOW_CORE) $(FLOW_LANE) $(LD) -o build/release/aigen_parquet_bench

PARQUET_WRITE = src/aigen_parquet_write.c
PARQUET_WRITE_LANE = src/aigen_parquet_write_lane.c src/aigen_parquet_write_codegen.c

build/test_parquet_write: tests/test_parquet_write.c $(PARQUET_CORE) $(PARQUET_WRITE) $(PARQUET_HEADERS) | build
	$(CC) $(CFLAGS) -Iinclude tests/test_parquet_write.c $(PARQUET_CORE) $(PARQUET_WRITE) -o $@

build/test_parquet_write_kernel: tests/test_parquet_write_kernel.c $(PARQUET_CORE) $(PARQUET_WRITE) $(PARQUET_WRITE_LANE) $(PARQUET_HEADERS) | build
	$(CC) $(CFLAGS) $(INC) tests/test_parquet_write_kernel.c $(PARQUET_CORE) $(PARQUET_WRITE) $(PARQUET_WRITE_LANE) $(LD) -o $@

build/aigen_parquet_write_bench: src/aigen_parquet_write_bench.c $(PARQUET_CORE) $(PARQUET_WRITE) $(PARQUET_WRITE_LANE) $(PARQUET_HEADERS) src/aigen_flow_data.c src/aigen_flow_alloc.c src/aigen_flow_plan.c include/aigen_region_perf.h | build
	$(CC) $(CFLAGS) $(INC) src/aigen_parquet_write_bench.c $(PARQUET_CORE) $(PARQUET_WRITE) $(PARQUET_WRITE_LANE) src/aigen_flow_data.c src/aigen_flow_alloc.c src/aigen_flow_plan.c $(LD) -o $@

release-parquet-write: check-env
	@mkdir -p build/release
	$(ZIG) cc -O3 -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
	  -ffile-prefix-map=$(CURDIR)=. $(INC) src/aigen_parquet_write_bench.c $(PARQUET_CORE) $(PARQUET_WRITE) $(PARQUET_WRITE_LANE) src/aigen_flow_data.c src/aigen_flow_alloc.c src/aigen_flow_plan.c $(LD) -o build/release/aigen_parquet_write_bench

build/aigen_join.o: src/aigen_join.c include/aigen_join.h include/aigen.h | build
	$(CC) $(CFLAGS) -Iinclude -c $< -o $@

build/aigen_join_bench.o: src/aigen_join_bench.c include/aigen_join.h include/aigen_autobench_metrics.h \
                          include/aigen_join_codegen.h include/aigen.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/aigen_join_codegen.o: src/aigen_join_codegen.c include/aigen_join.h \
                            include/aigen_join_codegen.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/aigen_join_grid.o: src/aigen_join_grid.c include/aigen_join.h \
                         include/aigen_join_codegen.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/aigen_join_bench: build/aigen_join_bench.o build/aigen_join.o \
                        build/aigen_join_codegen.o build/aigen_join_grid.o \
                        build/aigen_data.o
	@test -f $(JITKIT_DIR)/build/libjitkit.a || { \
	  echo "missing lane: $(JITKIT_DIR)/build/libjitkit.a"; exit 2; }
	$(CC) $^ $(LD) -o $@

build/aigen_plans.o: src/aigen_plans.c include/aigen_plans.h include/aigen.h | build
	$(CC) $(CFLAGS) -Iinclude -c $< -o $@

# The link rule proves the lane is present. A guard that lives only in a separate
# `check-env` target is vacuous when make considers the binary up to date -- CI
# caught exactly that: "build/aigen_bench is up to date" answered a missing lane
# with success.
build/aigen_bench: build/aigen_bench.o build/aigen_codegen.o build/aigen_plan.o \
                   build/aigen_data.o build/aigen_plans.o
	@test -f $(JITKIT_DIR)/build/libjitkit.a || { \
	  echo "missing lane: $(JITKIT_DIR)/build/libjitkit.a"; exit 2; }
	$(CC) $^ $(LD) -o $@

build/aigen_autobench.o: src/aigen_autobench.c include/aigen.h include/aigen_plans.h include/aigen_codegen.h include/aigen_kernel.h include/aigen_autobench_metrics.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/aigen_autobench: build/aigen_autobench.o build/aigen_codegen.o \
                       build/aigen_plan.o build/aigen_data.o build/aigen_plans.o
	@test -f $(JITKIT_DIR)/build/libjitkit.a || { \
	  echo "missing lane: $(JITKIT_DIR)/build/libjitkit.a"; exit 2; }
	$(CC) $^ $(LD) -o $@

# --- gates -------------------------------------------------------------------

# --- root-native raw source/sink and relational full chain ------------------

RAW_CORE = src/aigen_raw.c src/aigen_tsv_sink.c
REL_CORE = src/aigen_rel.c src/aigen_rel_tpch.c src/aigen_rel_policy.c src/aigen_rel_raw.c src/aigen_rel_host.c
REL_LANE = src/aigen_rel_lane.c src/aigen_rel_codegen.c src/aigen_rel_flow_bridge.c \
           src/aigen_flow_alloc.c src/aigen_flow_data.c src/aigen_flow_plan.c \
           src/aigen_flow_codegen.c src/aigen_flow_lane.c
REL_HEADERS = $(wildcard include/aigen_rel*.h) include/aigen_raw.h include/aigen_tsv_sink.h

build/test_raw: tests/test_raw.c $(RAW_CORE) include/aigen_raw.h include/aigen_tsv_sink.h | build
	$(CC) $(CFLAGS) -Iinclude tests/test_raw.c $(RAW_CORE) -o $@

build/test_vortex_source: tests/test_vortex_source.c src/aigen_vortex_source.c include/aigen_vortex_source.h | build
	$(CC) $(CFLAGS) -Iinclude tests/test_vortex_source.c src/aigen_vortex_source.c -o $@

build/aigen_vortex_source_bench: src/aigen_vortex_source_bench.c src/aigen_vortex_source.c src/aigen_flow_data.c src/aigen_flow_alloc.c src/aigen_flow_plan.c include/aigen_vortex_source.h | build
	$(CC) $(CFLAGS) -Iinclude src/aigen_vortex_source_bench.c src/aigen_vortex_source.c src/aigen_flow_data.c src/aigen_flow_alloc.c src/aigen_flow_plan.c -o $@

build/test_rel: tests/test_rel.c $(REL_CORE) $(RAW_CORE) $(REL_HEADERS) | build
	$(CC) $(CFLAGS) -Iinclude tests/test_rel.c $(REL_CORE) $(RAW_CORE) -o $@

# Optional index-adapter test against the user's fidx library (test only; not
# part of full-chain measurements or comparisons). Pass FIDX_DIR to a fidx
# checkout exposing include/fidx.h and src/*.c.
FIDX_DIR ?= ../fidx
FIDX_REF ?= 0097796dd49ffe1ac8513a255002b2b7716f68b8
FIDX_SRC := $(wildcard $(FIDX_DIR)/src/*.c)

build/test_fidx: tests/test_fidx.c tests/legacy_signature_index.c tests/legacy_signature_index.h src/aigen_raw.c include/aigen_raw.h $(FIDX_SRC) | build
	@test -f "$(FIDX_DIR)/include/fidx.h" || { echo "missing fidx at $(FIDX_DIR); set FIDX_DIR=<fidx checkout>"; exit 2; }
	$(CC) $(CFLAGS) -D_FILE_OFFSET_BITS=64 -DFIDX_TEST_REF='"$(FIDX_REF)"' -Iinclude -Itests -I$(FIDX_DIR)/include tests/test_fidx.c tests/legacy_signature_index.c src/aigen_raw.c $(FIDX_SRC) -lm -o $@

test-fidx: build/test_fidx
	./build/test_fidx

build/test_rel_kernel: tests/test_rel_kernel.c $(REL_CORE) $(REL_LANE) $(RAW_CORE) $(REL_HEADERS) | build
	$(CC) $(CFLAGS) $(INC) tests/test_rel_kernel.c $(REL_CORE) $(REL_LANE) $(RAW_CORE) $(LD) -o $@

build/aigen_rel_bench: src/aigen_rel_bench.c $(REL_CORE) $(REL_LANE) $(RAW_CORE) $(REL_HEADERS) | build
	$(CC) $(CFLAGS) $(INC) src/aigen_rel_bench.c $(REL_CORE) $(REL_LANE) $(RAW_CORE) $(LD) -o $@

build/test_plan.o: tests/test_plan.c include/aigen.h | build
	$(CC) $(CFLAGS) -Iinclude -c $< -o $@

build/test_plan: build/test_plan.o build/aigen_plan.o build/aigen_data.o \
                 build/aigen_plans.o
	$(CC) $^ -o $@

build/test_join.o: tests/test_join.c include/aigen_join.h include/aigen.h | build
	$(CC) $(CFLAGS) -Iinclude -c $< -o $@

build/test_join: build/test_join.o build/aigen_join.o build/aigen_data.o
	$(CC) $^ -o $@

build/test_join_kernel.o: tests/test_join_kernel.c include/aigen_join.h \
                          include/aigen_join_codegen.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

build/test_join_policy.o: tests/test_join_policy.c include/aigen_join_policy.h | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

# The policy is pure C with no LLVM in it, so it links standalone.
build/test_join_policy: build/test_join_policy.o build/aigen_join_policy.o
	$(CC) $^ -o $@

build/test_join_kernel: build/test_join_kernel.o build/aigen_join_codegen.o \
                        build/aigen_join.o build/aigen_data.o
	@test -f $(JITKIT_DIR)/build/libjitkit.a || { \
	  echo "missing lane: $(JITKIT_DIR)/build/libjitkit.a"; exit 2; }
	$(CC) $^ $(LD) -o $@

# Exhaustive model of the join kernel's probe/partition rules, with mutation
# checks. Pure Python, no dependencies, sub-second: a kernel that cannot
# terminate must be caught here, not by a measurement that hangs.
verify:
	@python3 scripts/formal_join.py

# `make test` is the toolchain-free gate: it must pass on a host with no LLVM.
# Anything that links the lane is built by `make check-env` targets instead.
test: verify build/test_plan build/test_join build/test_q6 build/test_flow build/test_flow_alloc build/test_parquet build/test_parquet_write build/test_raw build/test_rel build/test_vortex_source
	./build/test_plan
	./build/test_join
	./build/test_q6
	./build/test_flow
	./build/test_flow_alloc
	./build/test_parquet
	./build/test_parquet_write
	./build/test_raw
	./build/test_rel
	./build/test_vortex_source

# Optional comparison tooling requires the operator's DuckDB Python environment.
.PHONY: test-compare-q3
test-compare-q3:
	$(PYTHON) tests/test_compare_q3.py
	$(PYTHON) tests/test_auto_plan.py

test-q6-tools:
	$(PYTHON) tests/test_q6_tools.py
	$(PYTHON) tests/test_auto_plan.py

test-flow-tools:
	$(PYTHON) tests/test_flow_tools.py
	$(PYTHON) tests/test_auto_plan.py
	$(PYTHON) tests/test_fullchain_opt.py
	$(PYTHON) tests/test_optimization_advisor.py
	$(PYTHON) tests/test_capability_registry.py

test-opt-framework:
	$(PYTHON) tests/test_fullchain_opt.py

test-parquet-tools: build/aigen_parquet_bench build/aigen_parquet_write_bench
	$(PYTHON) tests/test_parquet_tools.py

test-suite-tools:
	$(PYTHON) tests/test_compare_rel_tpch.py
	$(PYTHON) tests/test_compare_q3.py
	$(PYTHON) tests/test_compare_q5.py
	$(PYTHON) tests/test_compare_q7.py
	$(PYTHON) tests/test_compare_q8.py
	$(PYTHON) tests/test_compare_q10.py
	$(PYTHON) tests/test_compare_q11.py
	$(PYTHON) tests/test_compare_q18.py
	$(PYTHON) tests/test_compare_q12.py
	$(PYTHON) tests/test_compare_q13.py
	$(PYTHON) tests/test_compare_q14.py
	$(PYTHON) tests/test_compare_q15.py
	$(PYTHON) tests/test_compare_q17.py
	$(PYTHON) tests/test_compare_q19.py
	$(PYTHON) tests/test_compare_q22.py
	$(PYTHON) tests/test_compare_q9.py
	$(PYTHON) tests/test_compare_q16.py
	$(PYTHON) tests/test_compare_q20.py
	$(PYTHON) tests/test_compare_q21.py
	$(PYTHON) tests/test_compare_q2.py
	$(PYTHON) tests/test_auto_plan.py
	$(PYTHON) tests/test_join_order.py

test-lane: check-env test build/aigen_bench build/aigen_autobench \
           build/aigen_join_bench build/test_join_kernel build/test_join_policy \
           build/aigen_q6_bench build/test_q6_kernel build/aigen_flow_bench build/test_flow_kernel \
           build/aigen_parquet_bench build/test_parquet_kernel build/test_parquet_write_kernel \
           build/aigen_rel_bench build/test_rel_kernel
	./build/test_flow_kernel
	./build/test_q6_kernel
	./build/test_parquet_kernel
	./build/test_parquet_write_kernel
	./build/test_join_policy
	./build/test_join_kernel
	./build/test_rel_kernel
	@# The order-preserving slot must be exact too: it changes where every key lives.
	AIGEN_GATE_LOW_HASH=1 ./build/test_join_kernel
	AIGEN_GATE_COUNTS32=1 ./build/test_join_kernel
	AIGEN_GATE_COUNTS32=1 AIGEN_GATE_LOW_HASH=1 AIGEN_GATE_SLOTS_B8=1 ./build/test_join_kernel
	AIGEN_GATE_BUFFER=1 AIGEN_GATE_COUNTS32=1 AIGEN_GATE_LOW_HASH=1 ./build/test_join_kernel
	AIGEN_GATE_DEFER_COUNT=1 ./build/test_join_kernel
	AIGEN_GATE_DEFER_COUNT=1 AIGEN_GATE_COUNTS32=1 AIGEN_GATE_LOW_HASH=1 ./build/test_join_kernel
	AIGEN_GATE_DEFER_COUNT=1 AIGEN_GATE_COUNTS32=1 AIGEN_GATE_SLOTS_B8=1 ./build/test_join_kernel
	AIGEN_GATE_DEFER_COUNT=2 ./build/test_join_kernel
	AIGEN_GATE_DEFER_COUNT=2 AIGEN_GATE_COUNTS32=1 AIGEN_GATE_LOW_HASH=1 ./build/test_join_kernel
	AIGEN_GATE_DEFER_COUNT=2 AIGEN_GATE_COUNTS32=1 AIGEN_GATE_SLOTS_B8=1 ./build/test_join_kernel
	AIGEN_GATE_BLOCK_PREDICATE=1 ./build/test_join_kernel # code-lint: allow(whitespace.tab)
	AIGEN_GATE_HOIST_POINTERS=1 ./build/test_join_kernel # code-lint: allow(whitespace.tab)
	AIGEN_GATE_BLOCKED_BLOOM=1 AIGEN_GATE_BLOCK_PREDICATE=1 ./build/test_join_kernel # code-lint: allow(whitespace.tab)
	AIGEN_GATE_BITMAP_FILTER=1 ./build/test_join_kernel # code-lint: allow(whitespace.tab)
	AIGEN_GATE_SORTED_MERGE=1 ./build/test_join_kernel # code-lint: allow(whitespace.tab)
	AIGEN_GATE_GRANULE=1 ./build/test_join_kernel # code-lint: allow(whitespace.tab)
	@echo "lane binaries built: aigen_bench aigen_autobench aigen_join_bench"

# Fil-C gates every translation unit that does not link LLVM: the dataset
# validator, the plan/oracle and their test.
# The policy is only correct if it agrees with what was measured: check it against
# the two scale receipts that decided the shape.
check-policy: build/test_join_policy
	python3 scripts/check_policy.py \
	  --receipt docs/receipts/join-grid-slots-2026-12-17.json \
	  --groups 726663 --cores 4
	python3 scripts/check_policy.py \
	  --receipt docs/receipts/join-grid-sf2-compact-2026-12-17.json \
	  --groups 1455819 --cores 4

test-filc:
	@command -v $(FILCC) >/dev/null 2>&1 || { echo "filcc not found (set FILCC)"; exit 2; }
	@mkdir -p build/filc
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  tests/test_parquet.c $(PARQUET_CORE) -o build/filc/test_parquet
	./build/filc/test_parquet
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  tests/test_parquet_write.c $(PARQUET_CORE) $(PARQUET_WRITE) -o build/filc/test_parquet_write
	./build/filc/test_parquet_write
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  tests/test_flow.c $(FLOW_CORE) -o build/filc/test_flow
	./build/filc/test_flow
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  tests/test_flow_alloc.c src/aigen_flow_alloc.c -o build/filc/test_flow_alloc
	./build/filc/test_flow_alloc
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  tests/test_q6.c src/aigen_q6.c -o build/filc/test_q6
	./build/filc/test_q6
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  -c tests/test_plan.c -o build/filc/test_plan.o
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  -c src/aigen_plan.c -o build/filc/aigen_plan.o
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  -c src/aigen_join.c -o build/filc/aigen_join.o
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  -c src/aigen_data.c -o build/filc/aigen_data.o
	$(FILCC) build/filc/test_plan.o build/filc/aigen_plan.o \
	  build/filc/aigen_data.o -o build/filc/test_plan
	./build/filc/test_plan
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  -c tests/test_join.c -o build/filc/test_join.o
	$(FILCC) build/filc/test_join.o build/filc/aigen_join.o \
	  build/filc/aigen_data.o -o build/filc/test_join
	./build/filc/test_join
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  tests/test_raw.c $(RAW_CORE) -o build/filc/test_raw
	./build/filc/test_raw
	$(FILCC) -O2 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude \
	  tests/test_rel.c $(REL_CORE) $(RAW_CORE) -o build/filc/test_rel
	./build/filc/test_rel

test-asan: check-env
	@mkdir -p build/asan
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L -Iinclude tests/test_parquet.c $(PARQUET_CORE) -o build/asan/test_parquet
	ASAN_OPTIONS=detect_leaks=0 ./build/asan/test_parquet
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L -Iinclude tests/test_parquet_write.c $(PARQUET_CORE) $(PARQUET_WRITE) -o build/asan/test_parquet_write
	ASAN_OPTIONS=detect_leaks=0 ./build/asan/test_parquet_write
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L $(INC) tests/test_parquet_kernel.c $(PARQUET_CORE) $(PARQUET_LANE) $(FLOW_CORE) $(FLOW_LANE) $(LD) -o build/asan/test_parquet_kernel
	ASAN_OPTIONS=detect_leaks=0 ./build/asan/test_parquet_kernel
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L $(INC) tests/test_parquet_write_kernel.c $(PARQUET_CORE) $(PARQUET_WRITE) $(PARQUET_WRITE_LANE) $(LD) -o build/asan/test_parquet_write_kernel
	ASAN_OPTIONS=detect_leaks=0 ./build/asan/test_parquet_write_kernel
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L $(INC) tests/test_flow_kernel.c $(FLOW_CORE) $(FLOW_LANE) $(LD) -o build/asan/test_flow_kernel
	ASAN_OPTIONS=detect_leaks=0 ./build/asan/test_flow_kernel
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L -Iinclude tests/test_flow_alloc.c src/aigen_flow_alloc.c -o build/asan/test_flow_alloc
	ASAN_OPTIONS=detect_leaks=0 ./build/asan/test_flow_alloc
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L -Iinclude tests/test_flow.c $(FLOW_CORE) -o build/asan/test_flow
	ASAN_OPTIONS=detect_leaks=0 ./build/asan/test_flow
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L $(INC) tests/test_q6_kernel.c src/aigen_q6.c \
	  src/aigen_q6_codegen.c src/aigen_q6_lane.c $(LD) -o build/asan/test_q6_kernel
	ASAN_OPTIONS=detect_leaks=0 ./build/asan/test_q6_kernel
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L $(INC) -c src/aigen_codegen.c -o build/asan/aigen_codegen.o
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L $(INC) -c src/aigen_bench.c -o build/asan/aigen_bench.o
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L -Iinclude -c src/aigen_plan.c -o build/asan/aigen_plan.o
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L -Iinclude -c src/aigen_plans.c -o build/asan/aigen_plans.o
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L -Iinclude -c src/aigen_data.c -o build/asan/aigen_data.o
	$(CC) -fsanitize=address,undefined build/asan/aigen_bench.o \
	  build/asan/aigen_codegen.o build/asan/aigen_plan.o build/asan/aigen_plans.o build/asan/aigen_data.o \
	  $(LD) -o build/asan/aigen_bench
	$(CC) -O1 -g -std=c11 -fsanitize=address,undefined -fno-omit-frame-pointer \
	  -D_POSIX_C_SOURCE=200809L $(INC) tests/test_join_kernel.c \
	  src/aigen_join_codegen.c src/aigen_join.c src/aigen_data.c $(LD) \
	  -o build/asan/test_join_kernel
	AIGEN_GATE_COUNTS32=1 AIGEN_GATE_LOW_HASH=1 AIGEN_GATE_SLOTS_B8=1 ./build/asan/test_join_kernel
	AIGEN_GATE_BUFFER=1 AIGEN_GATE_COUNTS32=1 AIGEN_GATE_LOW_HASH=1 ./build/asan/test_join_kernel
	@echo "asan build ready: .tmp/tpch_sf01.aigen + build/asan/aigen_bench"

# --- autonomy loop -----------------------------------------------------------
#
# Two rounds, executed in order, with the plan between them. The decisions live
# in docs/receipts/ after a run; rerun both to reproduce them.

# 21 rounds, not 15: on this shared 4 vCPU host, 15 rounds left most candidates
# above the relMAD gate and resolved nothing (feedback/0006).
ROUNDS ?= 9
AUTOPLAN_ROUNDS ?= 21

join: check-env build/aigen_join_bench corpus
	./build/aigen_join_bench .tmp/ord_sf01.aigen .tmp/li_sf01.aigen \
	  --capacity 262144

autobench: check-env build/aigen_autobench corpus
	./build/aigen_autobench .tmp/tpch_sf01.aigen .tmp/receipt-r1.json --rounds $(ROUNDS)

autoplan: .tmp/receipt-r1.json
	python3 scripts/auto_plan.py --receipt .tmp/receipt-r1.json \
	  --out .tmp/autoplan/plan-r1.json --rounds $(AUTOPLAN_ROUNDS)
	@echo "run the command printed above, then:"
	@echo "  python3 scripts/auto_plan.py --receipt .tmp/receipt-r2.json \\
	  --out .tmp/autoplan/plan-r2.json --rounds $(AUTOPLAN_ROUNDS)"

# --- corpus ------------------------------------------------------------------

corpus: .tmp/tpch_sf01.aigen

.tmp/tpch_sf01.aigen: scripts/export_tpch.py
	@mkdir -p .tmp
	$(PYTHON) scripts/export_tpch.py --scale 0.1 --out .tmp/tpch_sf01.aigen \
	  --parquet .tmp/tpch_sf01.parquet

generate: corpus

compare: build/aigen_bench corpus
	$(PYTHON) scripts/compare_duckdb.py --aigen .tmp/tpch_sf01.aigen \
	  --parquet .tmp/tpch_sf01.parquet --bench ./build/aigen_bench

# --- repository gates --------------------------------------------------------

lint-public:
	@python3 scripts/check-public-tree.py

MD_LINT ?= md-lint
DOCS = README.md AGENTS.md docs/dataset-format.md \
       docs/flow-pipeline.md docs/optimization-patterns.md \
       docs/fullchain-optimization-framework.md \
       docs/native-fullchain.md feedback/0140-native-fullchain-m0-m1.md \
       feedback/0141-native-fullchain-m2-q20-q21.md \
       feedback/0142-native-fullchain-m3-dbgen-raw-queries.md \
       feedback/0143-native-fullchain-m3-batch2-remaining-queries.md \
       feedback/0144-fullchain-raw-parser-fastpath.md \
       feedback/0145-fullchain-shared-buffer-reader.md \
       feedback/0146-fullchain-group-kernel-fastpath.md \
       feedback/0147-fullchain-optimization-framework.md \
       feedback/0148-fullchain-scan-filter-fusion.md \
       feedback/0149-fullchain-tiled-operator-fusion.md \
       feedback/0150-fullchain-lazy-payload-materialization.md \
       feedback/0151-fullchain-fanout-liveness-like-domain.md \
       feedback/0152-fullchain-join-build-swap.md \
       docs/models/optimization-admission/README.md \
       docs/models/q16-distinct/README.md \
       docs/models/q21-late-closure/README.md \
       docs/models/q20-threshold-closure/README.md \
       docs/models/q2-argmin-closure/README.md \
       docs/models/group-pipeline/README.md \
       docs/models/flow-alloc/README.md \
       feedback/0055-composable-flow-q1.md feedback/0056-packed-vector-accumulator.md \
       feedback/0057-expanded-validation-q1-q6.md feedback/0058-vector-tile-q1-q6.md \
       feedback/0059-present-group-vector.md feedback/0060-flow-allocator.md \
       feedback/0061-cpu-pipeline-vector.md feedback/0062-multipack-pipeline.md \
       feedback/0063-tpch-suite-and-sota.md feedback/0064-join-resource-layout.md \
       feedback/0065-join-cardinality-adaptive.md \
       feedback/0066-join-perf-paths.md \
       feedback/0067-join-methodology-research.md \
       feedback/0068-sorted-merge-join.md \
       feedback/0069-two-level-bucket-build.md \
       feedback/0070-theory-bitmap-filter.md \
       feedback/0071-granule-runtime-filter.md \
       feedback/0072-multi-table-join-order.md \
       feedback/0073-parallel-key-range-merge.md \
       feedback/0074-merge-cleanup.md \
       feedback/0075-build-predicate-mask.md \
       feedback/0076-probe-filter-rejected.md \
       feedback/0077-build-mask-full-block.md \
       feedback/0078-match-run-mask.md \
       feedback/0079-skip-run-mask.md \
       feedback/0080-native-target.md \
       feedback/0081-wide-skip.md \
       feedback/0082-fused-skip-match.md \
       feedback/0083-vector-build-mask.md \
       feedback/0084-block-pass-buffer.md \
       feedback/0085-dense-output-no-clear.md \
       feedback/0088-full-q3-semi-join.md \
       feedback/0089-full-q3-parallel-grid.md \
       feedback/0090-semi-fill-scratch-pack.md \
       feedback/0091-semi-fill-sequential-keys.md \
       feedback/0092-full-q3-strategy-sweep.md \
       feedback/0093-semi-mask-straight-line.md \
       feedback/0095-full-q3-mask-matrix.md \
       feedback/0096-semi-fill-sse2-direct-pack.md \
       feedback/0097-sorted-merge-skip-block.md \
       feedback/0098-semi-vector-filter.md \
       feedback/0099-probe-skip-binary-tail.md \
       feedback/0100-match-prefetch.md \
       feedback/0101-build-filter-diagnostic.md \
       feedback/0102-q4-coverage.md \
       feedback/0103-parquet-jit-vertical-slice.md \
       feedback/0104-parquet-write-io.md \
       feedback/0105-parquet-jit-decode-io.md \
       feedback/0106-parquet-decode-plans-io.md \
       feedback/0107-parquet-write-jit-lane.md \
       feedback/0108-parquet-typed-encode.md \
       feedback/0109-parquet-feature-decode.md \
       feedback/0110-tpch-q14-coverage.md \
       feedback/0111-join-gated-aggregate.md \
       feedback/0112-q14-join-elimination.md \
       feedback/0113-join-selectivity-strategy.md \
       feedback/0114-sparse-skip-tuning.md \
       feedback/0115-tpch-q15-coverage.md \
       feedback/0116-tpch-q10-coverage.md \
       feedback/0117-tpch-q19-coverage.md \
       feedback/0118-tpch-q12-coverage.md \
       feedback/0119-q12-single-pass.md \
       feedback/0120-tpch-q8-coverage.md \
       feedback/0121-tpch-q7-coverage.md \
       feedback/0122-tpch-q18-coverage.md \
       feedback/0123-tpch-q11-coverage.md \
       feedback/0124-sorted-merge-deferred-group-accum.md \
       feedback/0125-tpch-q5-coverage.md \
       feedback/0126-tpch-q13-coverage.md \
       feedback/0127-q12-predicate-flag.md \
       feedback/0128-tpch-q17-coverage.md \
       feedback/0129-q19-predicate-closure.md \
       feedback/0130-q22-coverage-and-module-boundary.md \
       feedback/0131-tpch-q9-coverage.md \
       feedback/0132-optimization-patterns-and-q16-coverage.md \
       feedback/0133-tpch-q21-coverage.md \
       feedback/0134-tpch-q20-coverage.md \
       feedback/0135-tpch-q2-coverage.md \
       feedback/README.md feedback/0054-q6-encoded-pipeline.md \
       docs/q6-pipeline.md docs/models/q6-pipeline/README.md \
       docs/receipts/handoff-2026-12-17.md feedback/README.md \
       feedback/0001-milestone-one.md feedback/0002-autonomy-loop.md \
       feedback/0003-masked-simd-and-tolerance.md \
       feedback/0004-prefilter-and-cost-split.md \
       feedback/0005-vec4-and-margin-rule.md \
       feedback/0006-per-plan-decisions-and-plan-space.md \
       feedback/0007-open-domain-and-the-moat.md \
       feedback/0008-hash-vec4-and-domain-cost.md \
       feedback/0009-block-pruning-and-layout.md \
       feedback/0010-local-partial-stage.md \
       feedback/0011-join-pipeline.md \
       feedback/0012-join-kernel.md \
       feedback/0013-join-cost-split.md \
       feedback/0014-runtime-filter.md \
       feedback/0015-prefetch.md \
       feedback/0016-process-and-the-systemic-gap.md \
       feedback/0017-join-grid.md \
       feedback/0018-align-engine-configuration.md \
       feedback/0019-resource-contract.md \
       feedback/0020-parallel-join-harness.md \
       feedback/0021-tests-before-measurements.md \
       feedback/0022-model-before-measurement.md \
       feedback/0023-rn-measurement-and-open-defect.md \
       feedback/0024-parallel-vs-duckdb.md \
       feedback/0025-cc-is-the-measurement-host.md \
       feedback/0026-batched-probe-measured.md \
       feedback/0027-duplicated-scan-quantified.md \
       feedback/0028-private-tables-rejected.md \
       feedback/0029-shared-table-races.md \
       feedback/0030-shared-table-slots.md \
       feedback/0031-duckdb-q3-aligned.md \
       feedback/0032-sf2-scaling.md \
       feedback/0033-compact-sums.md \
       feedback/0034-chain-walk-ceiling.md \
       feedback/0035-predicate-range.md \
       feedback/0036-adaptive-policy.md \
       feedback/0037-prefilter-not-for-this-join.md \
       feedback/0038-epoch-reset.md \
       feedback/0039-fused-clear-and-capacity.md \
       feedback/0040-build-prefetch.md \
       feedback/0041-build-access-cost.md \
       feedback/0042-radix-order-rejected.md \
       feedback/0043-bucketed-build.md \
       feedback/0044-radix-build-closed.md \
       feedback/0045-order-preserving-slot.md \
       feedback/0046-probe-decomposition.md \
       feedback/0047-batched-phase-gate-bug.md \
       feedback/0048-physical-duckdb2-baseline.md \
       feedback/0049-compact-counts-physical.md \
       feedback/0050-single-pass-build-buffer.md \
       feedback/0051-late-stage-margin-and-batch.md \
       feedback/0052-timed-clear-protocol.md \
       feedback/0053-count-entry-late-stage.md \
       docs/models/join-counts/README.md \
       docs/models/join-buffer/README.md \
       docs/models/join-count-phase/README.md \
       docs/models/optimization-advisor/README.md \
       feedback/0189-capability-layer-and-flow-scan-pool.md \
       feedback/0190-w26-flow-vector-aggregate-bridge.md \
       feedback/0191-w27-join-predicate-pushdown.md \
       feedback/0192-w28-join-build-prefilter.md \
       feedback/0193-w29-group-state-locality.md \
       feedback/0194-w30-probe-heavy-direct-join.md \
       feedback/0195-w31-sorted-stream-merge-join.md \
       feedback/0196-w32-sorted-semi-anti-merge.md \
       feedback/0197-w33-runtime-join-scan-filter.md \
       feedback/0198-w34-runtime-filter-skew-guard.md \
       feedback/0199-w35-runtime-filter-min-build.md \
       feedback/0200-w36-q17-join-before-group.md \
       feedback/0201-w37-q21-early-f-order-filter.md \
       feedback/0202-w38-group-having-fusion.md \
       feedback/0203-w40-raw-wide-slices.md \
       feedback/0204-w41-flow-bridge-packed-slice.md \
       feedback/0205-w42-runtime-swar-i32.md \
       feedback/0206-w44-runtime-early-reject.md \
       feedback/0207-w46-runtime-skip-rejected-macro.md \
       feedback/0208-w48-lazy-first-filter.md \
       feedback/0209-w49-runtime-precheck.md \
       feedback/0210-w50-runtime-sse-i32.md \
       feedback/0211-w51-runtime-skip-row.md \
       feedback/0212-w52-static-early-skip.md \
       feedback/0213-w53-merge-left4-branchless.md \
       feedback/0214-w54-static-filter-range.md \
       feedback/0215-w55-host-only-chain-fix.md \
       feedback/0216-w56-merge-mixed5.md \
       feedback/0217-w57-group-distinct-fastpath.md \
       feedback/0218-w58-group-count-cache.md \
       feedback/0219-w59-large-mmap-populate.md \
       feedback/0220-w60-merge-left3mixed.md \
       feedback/0221-w61-map-nonblock.md \
       feedback/0222-w62-explicit-lazy-mmap.md \
       feedback/0223-w63-anti-pair.md \
       feedback/0224-w64-hash8.md \
       feedback/0225-w65-direct4.md \
       feedback/0226-w66-group-tag.md \
       feedback/0227-w67-buildkey.md \
       feedback/0228-w68-semi-bitset.md \
       feedback/0229-w69-packed-tag.md \
       feedback/0230-w70-count-tag32.md \
       feedback/0231-w71-buildrun.md \
       feedback/0232-w72-counttight.md \
       feedback/0233-w73-eq32.md \
       feedback/0234-w74-openopt.md \
       feedback/0235-w75-rawv3.md \
       feedback/0236-w76-o3.md \
       feedback/0237-w77-unroll.md \
       feedback/0238-w78-compactstr.md \
       feedback/0239-w79-paralleleager.md \
       feedback/0240-w80-fairthreads.md \
       feedback/0241-w81-layouts.md \
       feedback/0242-w82-eagerlayout.md \
       feedback/0243-w83-compactmix.md \
       feedback/0244-w84-jitless.md \
       feedback/0245-w85-filterdate.md \
       feedback/0260-w102-rawscan.md \
       feedback/0261-w103-rowscan.md \
       feedback/0262-w104-broadscan.md \
       feedback/0263-w105-decode-group.md \
       feedback/0259-w101-hostdnf.md \
       feedback/0258-w100-g8pack.md \
       feedback/0257-w99-g8offset.md \
       feedback/0256-w97-grouprefetch.md \
       feedback/0255-w96-onepass.md \
       feedback/0254-w95-joinadmit.md \
       feedback/0253-w94-directruns.md \
       feedback/0252-w93-multijoin.md \
       feedback/0251-w92-liketail.md \
       feedback/0250-w91-likegroup.md \
       feedback/0249-w90-strgroup.md \
       feedback/0248-w88-keyedexpr.md \
       feedback/0247-w87-singledate.md \
       feedback/0246-w86-hostkernels.md \
       docs/receipts/host-xeon-e5-2697-v2-2026-12-16.md

lint-docs:
	@command -v $(MD_LINT) >/dev/null 2>&1 || { echo "md-lint not found (set MD_LINT)"; exit 2; }
	$(MD_LINT) check $(DOCS)
	$(MD_LINT) format $(DOCS) --check

hooks:
	git config core.hooksPath .githooks
	@echo "hooks installed: .githooks/pre-commit runs lint-public and lint-docs"

release-q6: check-env
	@command -v $(ZIG) >/dev/null 2>&1 || { echo "zig not found (set ZIG)"; exit 2; }
	@mkdir -p build/release
	$(ZIG) cc -O3 -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
	  -ffile-prefix-map=$(CURDIR)=. $(INC) src/aigen_q6_bench.c src/aigen_q6.c \
	  src/aigen_q6_codegen.c src/aigen_q6_lane.c $(LD) -o build/release/aigen_q6_bench

release: check-env release-q6 release-flow release-parquet release-parquet-write
	@command -v $(ZIG) >/dev/null 2>&1 || { echo "zig not found (set ZIG)"; exit 2; }
	@mkdir -p build/release
	$(ZIG) cc -O3 -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -ffile-prefix-map=$(CURDIR)=. \
	  $(INC) -c src/aigen_codegen.c -o build/release/aigen_codegen.o
	$(ZIG) cc -O3 -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -ffile-prefix-map=$(CURDIR)=. \
	  $(INC) -c src/aigen_bench.c -o build/release/aigen_bench.o
	$(ZIG) cc -O3 -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -Iinclude -c src/aigen_plan.c -o build/release/aigen_plan.o
	$(ZIG) cc -O3 -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -Iinclude -c src/aigen_plans.c -o build/release/aigen_plans.o
	$(ZIG) cc -O3 -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -Iinclude -c src/aigen_data.c -o build/release/aigen_data.o
	$(ZIG) cc build/release/*.o $(LD) -o build/release/aigen_bench
	@echo "release: build/release/aigen_bench"

clean:
	rm -rf build dist
