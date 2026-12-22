#!/usr/bin/env python3
"""Export TPC-H lineitem/orders/customer to ai-gen's columnar format and Parquet.

Development tool only: it runs on the operator's machine with DuckDB present and
is not part of the C build. Both outputs come from one DuckDB table, so the
kernel and the DuckDB baseline read identical values in identical row order.

    python3 scripts/export_tpch.py --scale 0.1 --out .tmp/tpch_sf01.aigen \
        --parquet .tmp/tpch_sf01.parquet

For full three-table TPC-H Q3, export the customer dimensions with
`--full-orders-out/--full-orders-parquet` and `--customer-out/--customer-parquet`.
Q4/Q14 dimension and probe exports are selected with their own flags; clustered
exports use `ORDER BY key, rowid` so multi-column exports preserve row alignment.
"""

import argparse
import struct
import sys

import duckdb

MAGIC = b"AIGENv1\x00"
HEADER_BYTES = 48
DESCRIPTOR_BYTES = 56
PAYLOAD_ALIGN = 64

# name, duckdb expression, column type (1 f64 / 2 i32 / 3 i8)
COLUMNS = [
    ("l_orderkey", "CAST(l_orderkey AS INTEGER)", 2),
    ("l_shipdate", "CAST(l_shipdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("l_quantity", "CAST(l_quantity AS DOUBLE)", 1),
    ("l_extendedprice", "CAST(l_extendedprice AS DOUBLE)", 1),
    ("l_discount", "CAST(l_discount AS DOUBLE)", 1),
    ("l_tax", "CAST(l_tax AS DOUBLE)", 1),
    ("l_returnflag", "CAST(l_returnflag AS VARCHAR)", 3),
    ("l_linestatus", "CAST(l_linestatus AS VARCHAR)", 3),
    ("l_shipinstruct", "CAST(l_shipinstruct AS VARCHAR)", 3),
]

ELEMENT = {1: 8, 2: 4, 3: 1}


def load_table(con, scale):
    con.execute("INSTALL tpch")
    con.execute("LOAD tpch")
    # dbgen appends to an existing table; an in-memory database per run is the
    # only way a repeated export cannot silently double the row count. A prior
    # version ran against a file database and did exactly that (1,201,144 rows
    # for SF0.1), so the guard is a real bug fix, not hygiene.
    con.execute("CALL dbgen(sf=" + str(scale) + ")")
    rows = con.execute("SELECT count(*) FROM lineitem").fetchone()[0]
    expected = int(round(6001215 * float(scale)))
    if abs(rows - expected) > expected * 0.01:
        raise SystemExit(
            f"dbgen produced {rows} rows, expected about {expected} for SF{scale}"
        )
    return rows


def plan_layout(rows):
    """Descriptor offsets are computable before any data is read."""
    descriptor_offset = HEADER_BYTES
    payload_offset = descriptor_offset + DESCRIPTOR_BYTES * len(COLUMNS)
    payload_offset = (payload_offset + PAYLOAD_ALIGN - 1) // PAYLOAD_ALIGN * PAYLOAD_ALIGN
    offsets = []
    cursor = payload_offset
    for _, _, kind in COLUMNS:
        offsets.append(cursor)
        cursor += rows * ELEMENT[kind]
        cursor = (cursor + PAYLOAD_ALIGN - 1) // PAYLOAD_ALIGN * PAYLOAD_ALIGN
    return payload_offset, offsets, cursor


def export_binary(con, path, rows, chunk_rows=200000, cluster=None,
                  table="lineitem", cluster_tiebreak=True):
    """Stream one column at a time into the container.

    SF1 has 6,001,215 rows; materialising every column as Python objects costs
    gigabytes on a 1 GiB host, so each column is fetched in chunks and packed
    straight into the file at its precomputed offset.
    """
    payload_offset, offsets, total = plan_layout(rows)

    with open(path, "wb") as out:
        out.write(MAGIC)
        out.write(struct.pack("<IIQQQ", 1, len(COLUMNS), rows,
                              HEADER_BYTES, payload_offset))
        out.write(struct.pack("<Q", 0))
        for (name, _, kind), offset in zip(COLUMNS, offsets):
            encoded = name.encode("ascii")
            out.write(encoded.ljust(24, b"\x00"))
            out.write(struct.pack("<IIQQ", kind, ELEMENT[kind], offset,
                                  rows * ELEMENT[kind]))
            out.write(struct.pack("<Q", 0))
        out.truncate(total)

        for index, (name, expr, kind) in enumerate(COLUMNS):
            # A clustered layout is a data decision, not a query decision: the
            # engine that ships per-block bounds expects the rows to arrive in
            # an order where those bounds are worth having.
            if cluster:
                order = f" ORDER BY {cluster}" + (
                    ", rowid" if cluster_tiebreak else "")
            else:
                order = ""
            cursor = con.execute(f"SELECT {expr} FROM {table}{order}")
            written = 0
            out.seek(offsets[index])
            while True:
                chunk = cursor.fetchmany(chunk_rows)
                if not chunk:
                    break
                count = len(chunk)
                if kind == 1:
                    blob = struct.pack(f"<{count}d", *(float(v[0]) for v in chunk))
                elif kind == 2:
                    blob = struct.pack(f"<{count}i", *(int(v[0]) for v in chunk))
                else:
                    blob = bytes(ord(str(v[0])[0]) & 0xFF for v in chunk)
                out.write(blob)
                written += count
            if written != rows:
                raise SystemExit(
                    f"column {name}: wrote {written} of {rows} rows"
                )
    return rows, total


ORDERS_COLUMNS = [
    ("o_orderkey", "CAST(o_orderkey AS INTEGER)", 2),
    ("o_orderdate", "CAST(o_orderdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("o_shippriority", "CAST(o_shippriority AS INTEGER)", 2),
]

FULL_ORDERS_COLUMNS = [
    ("o_orderkey", "CAST(o_orderkey AS INTEGER)", 2),
    ("o_custkey", "CAST(o_custkey AS INTEGER)", 2),
    ("o_orderdate", "CAST(o_orderdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("o_shippriority", "CAST(o_shippriority AS INTEGER)", 2),
]

CUSTOMER_COLUMNS = [
    ("c_custkey", "CAST(c_custkey AS INTEGER)", 2),
    ("c_mktsegment", "CAST(c_mktsegment AS VARCHAR)", 3),
]

Q4_ORDERS_COLUMNS = [
    ("o_orderkey", "CAST(o_orderkey AS INTEGER)", 2),
    ("o_orderdate", "CAST(o_orderdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("o_orderpriority", "CAST(ASCII(substr(o_orderpriority, 1, 1)) AS INTEGER)", 2),
]

Q4_LINEITEM_COLUMNS = [
    ("l_orderkey", "CAST(l_orderkey AS INTEGER)", 2),
    ("l_commitdate", "CAST(l_commitdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("l_receiptdate", "CAST(l_receiptdate - DATE '1970-01-01' AS INTEGER)", 2),
]

Q14_PART_COLUMNS = [
    ("p_partkey", "CAST(p_partkey AS INTEGER)", 2),
    ("p_promo", "CAST(ASCII(substr(p_type, 1, 1)) AS INTEGER)", 2),
]

# Revenue atoms: extendedprice cents * discount percent complement (100-pct)
# equals extendedprice * (1-discount) scaled by 10000, exact in f64.
Q14_LINEITEM_COLUMNS = [
    ("l_partkey", "CAST(l_partkey AS INTEGER)", 2),
    ("l_shipdate", "CAST(l_shipdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("l_extendedprice", "CAST(ROUND(l_extendedprice * 100) AS DOUBLE)", 1),
    ("l_discount", "CAST(ROUND(l_discount * 100) AS DOUBLE)", 1),
    ("l_q14_qualifies",
     "CAST(CASE WHEN l_shipdate >= DATE '1995-09-01' "
     "AND l_shipdate < DATE '1995-10-01' THEN 1 ELSE 0 END AS INTEGER)", 2),
]

# Q15 revenue view inputs: supplier key join, Q1-1996 shipdate range, and the
# same exact scale-10000 revenue atoms as Q14 so the winning revenue is an
# integer-valued f64 sum rather than a rounded float.
Q15_SUPPLIER_COLUMNS = [
    ("s_suppkey", "CAST(s_suppkey AS INTEGER)", 2),
]

Q15_LINEITEM_COLUMNS = [
    ("l_suppkey", "CAST(l_suppkey AS INTEGER)", 2),
    ("l_shipdate", "CAST(l_shipdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("l_extendedprice", "CAST(ROUND(l_extendedprice * 100) AS DOUBLE)", 1),
    ("l_discount", "CAST(ROUND(l_discount * 100) AS DOUBLE)", 1),
    ("l_q15_qualifies",
     "CAST(CASE WHEN l_shipdate >= DATE '1996-01-01' "
     "AND l_shipdate < DATE '1996-04-01' THEN 1 ELSE 0 END AS INTEGER)", 2),
]

# Q10 reuses the full orders export (orderkey, custkey, orderdate, shippriority)
# and adds a returnflag-encoded lineitem: 'R' becomes its ASCII code so the
# scalar probe predicate is i32 and takes the vector match-mask path.
Q10_LINEITEM_COLUMNS = [
    ("l_orderkey", "CAST(l_orderkey AS INTEGER)", 2),
    ("l_returnflag", "CAST(ASCII(substr(l_returnflag, 1, 1)) AS INTEGER)", 2),
    ("l_extendedprice", "CAST(ROUND(l_extendedprice * 100) AS DOUBLE)", 1),
    ("l_discount", "CAST(ROUND(l_discount * 100) AS DOUBLE)", 1),
]

# Q19 branch inputs: brand digits (11..55), the exact Q19 container membership
# class (1=SM CASE/BOX/PACK/PKG, 2=MED BAG/BOX/PKG/PACK, 3=LG CASE/BOX/PACK/PKG,
# else 0), part size, quantity in cents, and first shipmode/shipinstruct
# characters (A selects AIR/AIR REG, D selects DELIVER IN PERSON).
Q19_PART_COLUMNS = [
    ("p_partkey", "CAST(p_partkey AS INTEGER)", 2),
    ("p_brand_code", "CAST(substr(p_brand, 7, 2) AS INTEGER)", 2),
    ("p_container_class",
     "CAST(CASE "
     "WHEN p_container IN ('SM CASE','SM BOX','SM PACK','SM PKG') THEN 1 "
     "WHEN p_container IN ('MED BAG','MED BOX','MED PKG','MED PACK') THEN 2 "
     "WHEN p_container IN ('LG CASE','LG BOX','LG PACK','LG PKG') THEN 3 "
     "ELSE 0 END AS INTEGER)", 2),
    ("p_size", "CAST(p_size AS INTEGER)", 2),
    ("p_q19_match",
     "CAST(CASE WHEN "
     "(p_brand = 'Brand#12' AND p_container IN ('SM CASE','SM BOX','SM PACK','SM PKG') "
     "AND p_size BETWEEN 1 AND 5) OR "
     "(p_brand = 'Brand#23' AND p_container IN ('MED BAG','MED BOX','MED PKG','MED PACK') "
     "AND p_size BETWEEN 1 AND 10) OR "
     "(p_brand = 'Brand#34' AND p_container IN ('LG CASE','LG BOX','LG PACK','LG PKG') "
     "AND p_size BETWEEN 1 AND 15) "
     "THEN 1 ELSE 0 END AS INTEGER)", 2),
]

Q19_LINEITEM_COLUMNS = [
    ("l_partkey", "CAST(l_partkey AS INTEGER)", 2),
    ("l_quantity_cents", "CAST(ROUND(l_quantity * 100) AS INTEGER)", 2),
    ("l_extendedprice", "CAST(ROUND(l_extendedprice * 100) AS DOUBLE)", 1),
    ("l_discount", "CAST(ROUND(l_discount * 100) AS DOUBLE)", 1),
    ("l_shipmode_prefix", "CAST(ASCII(substr(l_shipmode, 1, 1)) AS INTEGER)", 2),
    ("l_shipinstruct_prefix", "CAST(ASCII(substr(l_shipinstruct, 1, 1)) AS INTEGER)", 2),
    ("l_q19_qualifies", "CAST(l_q19_qualifies AS INTEGER)", 2),
]

Q19_LINEITEM_SQL = (
    "CREATE OR REPLACE TEMP TABLE q19_lineitem AS "
    "SELECT l.l_partkey AS l_partkey, "
    "l.l_orderkey AS l_orderkey, "
    "l.l_linenumber AS l_linenumber, "
    "l.l_quantity AS l_quantity, "
    "l.l_extendedprice AS l_extendedprice, "
    "l.l_discount AS l_discount, "
    "l.l_shipmode AS l_shipmode, "
    "l.l_shipinstruct AS l_shipinstruct, "
    "CAST(CASE WHEN "
    "(p.p_brand = 'Brand#12' "
    "AND p.p_container IN ('SM CASE','SM BOX','SM PACK','SM PKG') "
    "AND l.l_quantity >= 1 AND l.l_quantity <= 11 "
    "AND p.p_size BETWEEN 1 AND 5 "
    "AND l.l_shipmode IN ('AIR','AIR REG') "
    "AND l.l_shipinstruct = 'DELIVER IN PERSON') OR "
    "(p.p_brand = 'Brand#23' "
    "AND p.p_container IN ('MED BAG','MED BOX','MED PKG','MED PACK') "
    "AND l.l_quantity >= 10 AND l.l_quantity <= 20 "
    "AND p.p_size BETWEEN 1 AND 10 "
    "AND l.l_shipmode IN ('AIR','AIR REG') "
    "AND l.l_shipinstruct = 'DELIVER IN PERSON') OR "
    "(p.p_brand = 'Brand#34' "
    "AND p.p_container IN ('LG CASE','LG BOX','LG PACK','LG PKG') "
    "AND l.l_quantity >= 20 AND l.l_quantity <= 30 "
    "AND p.p_size BETWEEN 1 AND 15 "
    "AND l.l_shipmode IN ('AIR','AIR REG') "
    "AND l.l_shipinstruct = 'DELIVER IN PERSON') "
    "THEN 1 ELSE 0 END AS INTEGER) AS l_q19_qualifies "
    "FROM lineitem l JOIN part p ON l.l_partkey = p.p_partkey"
)

# Q12 inputs: orders with orderdate and first priority character (1/2 are
# high), lineitem with first shipmode character (M/S are the MAIL/SHIP passes)
# and day-encoded ship/commit/receipt dates for column-to-column predicates.
Q12_ORDERS_COLUMNS = [
    ("o_orderkey", "CAST(o_orderkey AS INTEGER)", 2),
    ("o_orderdate", "CAST(o_orderdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("o_orderpriority", "CAST(ASCII(substr(o_orderpriority, 1, 1)) AS INTEGER)", 2),
]

Q18_ORDERS_COLUMNS = [
    ("o_orderkey", "CAST(o_orderkey AS INTEGER)", 2),
    ("o_custkey", "CAST(o_custkey AS INTEGER)", 2),
    ("o_orderdate", "CAST(o_orderdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("o_totalprice_cents",
     "CAST(ROUND(o_totalprice * 100) AS INTEGER)", 2),
]

Q18_LINEITEM_COLUMNS = [
    ("l_orderkey", "CAST(l_orderkey AS INTEGER)", 2),
    ("l_quantity_cents", "CAST(ROUND(l_quantity * 100) AS DOUBLE)", 1),
]

# Q11 inputs: build on the full part key domain, probe on partsupp clustered
# by partkey with a GERMANY-supplier flag and exact scale-100 value atoms.
Q11_PART_COLUMNS = [
    ("p_partkey", "CAST(p_partkey AS INTEGER)", 2),
]

Q11_PARTSUPP_COLUMNS = [
    ("ps_partkey", "CAST(ps_partkey AS INTEGER)", 2),
    ("ps_german", "CAST(ps_german AS INTEGER)", 2),
    ("ps_value_atoms", "CAST(ps_value_atoms AS DOUBLE)", 1),
]

# Q5 inputs: composite join key (orderkey * 32 + nationkey) encodes the
# customer-nation = supplier-nation condition, so one sorted-merge pass groups
# by (order, nation) and the formatter folds exact scale-10000 revenue atoms
# by the low 5-bit nation code. Orders are filtered to ASIA customers in 1994;
# lineitem is ordered by (orderkey, supplier nation) for the sorted merge.
Q5_ORDERS_COLUMNS = [
    ("o_join_key", "CAST(o_orderkey * 32 + c_nationkey AS INTEGER)", 2),
    ("o_orderdate", "CAST(o_orderdate AS INTEGER)", 2),
    ("o_cust_asia", "CAST(o_cust_asia AS INTEGER)", 2),
]

Q5_LINEITEM_COLUMNS = [
    ("l_join_key", "CAST(l_orderkey * 32 + l_supp_nation AS INTEGER)", 2),
    ("l_revenue_atoms",
     "CAST(ROUND(l_extendedprice * 100) * (100 - ROUND(l_discount * 100)) AS DOUBLE)", 1),
]

# Q13 inputs: all customers sorted by c_custkey build the sorted-merge key
# domain, so every customer emits a dense group even with zero qualifying
# orders; orders are clustered by o_custkey with the comment exclusion encoded
# as an i32 flag and o_orderkey as deterministic tie-breaker.
Q13_CUSTOMER_COLUMNS = [
    ("c_custkey", "CAST(c_custkey AS INTEGER)", 2),
]

Q13_ORDERS_COLUMNS = [
    ("o_custkey", "CAST(o_custkey AS INTEGER)", 2),
    ("o_qualifies",
     "CAST(CASE WHEN o_comment NOT LIKE '%special%requests%' THEN 1 ELSE 0 END AS INTEGER)", 2),
]

# Q22 inputs: seven country-code build groups, customer account cents and a
# row-local qualification flag folding the country list, global balance average
# and no-orders-in-1993 anti-join. Raw customer/orders mirrors stay standard.
Q22_COUNTRY_COLUMNS = [
    ("c_cntrycode", "CAST(c_cntrycode AS INTEGER)", 2),
]

Q22_CUSTOMER_COLUMNS = [
    ("c_cntrycode", "CAST(c_cntrycode AS INTEGER)", 2),
    ("c_acctbal_cents", "CAST(c_acctbal_cents AS DOUBLE)", 1),
    ("c_q22_qualifies", "CAST(c_q22_qualifies AS INTEGER)", 2),
]

Q9_GROUP_COLUMNS = [
    ("g_q9_key", "CAST(g_q9_key AS INTEGER)", 2),
]

Q9_LINEITEM_COLUMNS = [
    ("l_q9_group_key", "CAST(l_q9_group_key AS INTEGER)", 2),
    ("l_q9_green", "CAST(l_q9_green AS INTEGER)", 2),
    ("l_q9_amount_atoms", "CAST(l_q9_amount_atoms AS DOUBLE)", 1),
]

Q9_GROUP_SQL = (
    "CREATE OR REPLACE TEMP TABLE q9_group AS "
    "WITH ranked_nation AS ("
    "SELECT n_nationkey, "
    "CAST(ROW_NUMBER() OVER (ORDER BY n_name) - 1 AS INTEGER) AS nation_rank "
    "FROM nation), "
    "years AS ("
    "SELECT DISTINCT CAST(EXTRACT(year FROM o_orderdate) AS INTEGER) AS o_year "
    "FROM orders) "
    "SELECT CAST(1 + rn.nation_rank * 8 + (1998 - y.o_year) AS INTEGER) "
    "AS g_q9_key FROM ranked_nation rn CROSS JOIN years y"
)

Q16_GROUP_COLUMNS = [
    ("g_q16_key", "CAST(g_q16_key AS INTEGER)", 2),
    ("g_q16_brand_rank", "CAST(g_q16_brand_rank AS INTEGER)", 2),
    ("g_q16_type_rank", "CAST(g_q16_type_rank AS INTEGER)", 2),
    ("g_q16_size", "CAST(g_q16_size AS INTEGER)", 2),
]

Q16_PROBE_COLUMNS = [
    ("p_q16_group_key", "CAST(p_q16_group_key AS INTEGER)", 2),
    ("p_q16_suppkey", "CAST(p_q16_suppkey AS INTEGER)", 2),
]

Q16_GROUPED = (
    "brand_ranks AS ("
    "SELECT p_brand, CAST(ROW_NUMBER() OVER (ORDER BY p_brand) - 1 AS INTEGER) "
    "AS brand_rank FROM (SELECT DISTINCT p_brand FROM part)), "
    "type_ranks AS ("
    "SELECT p_type, CAST(ROW_NUMBER() OVER (ORDER BY p_type) - 1 AS INTEGER) "
    "AS type_rank FROM (SELECT DISTINCT p_type FROM part)), "
    "bad_suppliers AS (SELECT s_suppkey FROM supplier "
    "WHERE s_comment LIKE '%Customer%Complaints%'), "
    "qual AS (SELECT p.p_partkey, br.brand_rank, tr.type_rank, "
    "CAST(p.p_size AS INTEGER) AS p_size FROM part p "
    "JOIN brand_ranks br ON p.p_brand = br.p_brand "
    "JOIN type_ranks tr ON p.p_type = tr.p_type "
    "WHERE p.p_brand <> 'Brand#45' "
    "AND p.p_type NOT LIKE 'MEDIUM POLISHED%' "
    "AND p.p_size IN (49, 14, 23, 45, 19, 3, 36, 9)) "
)

Q16_GROUP_SQL = (
    "CREATE OR REPLACE TEMP TABLE q16_group AS "
    "WITH " + Q16_GROUPED +
    ", valid_pairs AS (SELECT DISTINCT q.brand_rank, q.type_rank, q.p_size "
    "FROM qual q JOIN partsupp ps ON ps.ps_partkey = q.p_partkey "
    "WHERE ps.ps_suppkey NOT IN (SELECT s_suppkey FROM bad_suppliers)), "
    "ranked AS (SELECT brand_rank, type_rank, p_size, "
    "CAST(ROW_NUMBER() OVER (ORDER BY brand_rank, type_rank, p_size) AS INTEGER) "
    "AS g_q16_key FROM valid_pairs) "
    "SELECT g_q16_key, brand_rank AS g_q16_brand_rank, "
    "type_rank AS g_q16_type_rank, p_size AS g_q16_size FROM ranked"
)

Q16_PROBE_SQL = (
    "CREATE OR REPLACE TEMP TABLE q16_probe AS "
    "WITH " + Q16_GROUPED +
    ", pairs AS (SELECT DISTINCT q.brand_rank, q.type_rank, q.p_size, "
    "CAST(ps.ps_suppkey AS INTEGER) AS p_q16_suppkey "
    "FROM qual q JOIN partsupp ps ON ps.ps_partkey = q.p_partkey "
    "WHERE ps.ps_suppkey NOT IN (SELECT s_suppkey FROM bad_suppliers)), "
    "groups AS (SELECT brand_rank, type_rank, p_size, "
    "CAST(ROW_NUMBER() OVER (ORDER BY brand_rank, type_rank, p_size) AS INTEGER) "
    "AS g_q16_key FROM (SELECT DISTINCT brand_rank, type_rank, p_size FROM pairs)) "
    "SELECT g.g_q16_key AS p_q16_group_key, ps.p_q16_suppkey "
    "FROM pairs ps JOIN groups g ON ps.brand_rank = g.brand_rank "
    "AND ps.type_rank = g.type_rank AND ps.p_size = g.p_size"
)

Q21_BUILD_COLUMNS = [
    ("g_q21_key", "CAST(g_q21_key AS INTEGER)", 2),
    ("g_q21_name_rank", "CAST(g_q21_name_rank AS INTEGER)", 2),
]

Q21_PROBE_COLUMNS = [
    ("p_q21_suppkey", "CAST(p_q21_suppkey AS INTEGER)", 2),
]

Q21_BUILD_SQL = (
    "CREATE OR REPLACE TEMP TABLE q21_build AS "
    "WITH ranked AS ("
    "SELECT s_suppkey, s_name, s_nationkey, "
    "CAST(ROW_NUMBER() OVER (ORDER BY s_name) - 1 AS INTEGER) AS name_rank "
    "FROM supplier) "
    "SELECT CAST(r.s_suppkey AS INTEGER) AS g_q21_key, "
    "CAST(r.name_rank AS INTEGER) AS g_q21_name_rank "
    "FROM ranked r JOIN nation n ON r.s_nationkey = n.n_nationkey "
    "WHERE n.n_name = 'SAUDI ARABIA'"
)

# The correlated EXISTS/NOT EXISTS pair closes per order: a late l1 row
# qualifies when its order is F with at least two suppliers, and when its
# supplier is the only supplier with a late lineitem in that order. The
# duplicate late rows of that supplier each produce one probe row, preserving
# the standard count(*).
Q21_PROBE_SQL = (
    "CREATE OR REPLACE TEMP TABLE q21_probe AS "
    "WITH base AS ("
    "SELECT l_orderkey, l_suppkey, "
    "CASE WHEN l_receiptdate > l_commitdate THEN 1 ELSE 0 END AS is_late "
    "FROM lineitem), "
    "order_stats AS ("
    "SELECT l_orderkey, "
    "COUNT(DISTINCT l_suppkey) AS supplier_count, "
    "COUNT(DISTINCT CASE WHEN is_late = 1 THEN l_suppkey END) AS late_supplier_count, "
    "MIN(CASE WHEN is_late = 1 THEN l_suppkey END) AS late_suppkey "
    "FROM base GROUP BY l_orderkey), "
    "saudi AS ("
    "SELECT s.s_suppkey FROM supplier s "
    "JOIN nation n ON s.s_nationkey = n.n_nationkey "
    "WHERE n.n_name = 'SAUDI ARABIA') "
    "SELECT CAST(l.l_suppkey AS INTEGER) AS p_q21_suppkey "
    "FROM base l "
    "JOIN orders o ON o.o_orderkey = l.l_orderkey "
    "JOIN order_stats os ON os.l_orderkey = l.l_orderkey "
    "JOIN saudi sa ON sa.s_suppkey = l.l_suppkey "
    "WHERE o.o_orderstatus = 'F' "
    "AND l.is_late = 1 "
    "AND os.supplier_count >= 2 "
    "AND os.late_supplier_count = 1 "
    "AND os.late_suppkey = l.l_suppkey"
)

Q20_BUILD_COLUMNS = [
    ("g_q20_key", "CAST(g_q20_key AS INTEGER)", 2),
    ("g_q20_name_rank", "CAST(g_q20_name_rank AS INTEGER)", 2),
    ("g_q20_addr_rank", "CAST(g_q20_addr_rank AS INTEGER)", 2),
]

Q20_PROBE_COLUMNS = [
    ("p_q20_suppkey", "CAST(p_q20_suppkey AS INTEGER)", 2),
]

Q20_BUILD_SQL = (
    "CREATE OR REPLACE TEMP TABLE q20_build AS "
    "WITH ranked AS ("
    "SELECT s_suppkey, s_nationkey, "
    "CAST(ROW_NUMBER() OVER (ORDER BY s_name) - 1 AS INTEGER) AS name_rank, "
    "CAST(ROW_NUMBER() OVER (ORDER BY s_address, s_suppkey) - 1 AS INTEGER) "
    "AS addr_rank FROM supplier) "
    "SELECT CAST(r.s_suppkey AS INTEGER) AS g_q20_key, "
    "CAST(r.name_rank AS INTEGER) AS g_q20_name_rank, "
    "CAST(r.addr_rank AS INTEGER) AS g_q20_addr_rank "
    "FROM ranked r JOIN nation n ON r.s_nationkey = n.n_nationkey "
    "WHERE n.n_name = 'CANADA'"
)

# Exact threshold closure: ps_availqty > 0.5 * sum(l_quantity) for 1994
# lineitems at the same (partkey, suppkey) becomes
# 200 * ps_availqty > sum(round(l_quantity * 100)) in integer cents. The
# inner join drops pairs without 1994 lineitems, matching the NULL comparison.
Q20_PROBE_SQL = (
    "CREATE OR REPLACE TEMP TABLE q20_probe AS "
    "WITH forest_parts AS ("
    "SELECT p_partkey FROM part WHERE p_name LIKE 'forest%'), "
    "canada AS ("
    "SELECT s.s_suppkey FROM supplier s "
    "JOIN nation n ON s.s_nationkey = n.n_nationkey "
    "WHERE n.n_name = 'CANADA'), "
    "qty_1994 AS ("
    "SELECT l_partkey, l_suppkey, "
    "CAST(SUM(CAST(ROUND(l_quantity * 100) AS BIGINT)) AS BIGINT) "
    "AS qty_cents FROM lineitem "
    "WHERE l_shipdate >= DATE '1994-01-01' "
    "AND l_shipdate < DATE '1995-01-01' "
    "GROUP BY l_partkey, l_suppkey) "
    "SELECT DISTINCT CAST(ps.ps_suppkey AS INTEGER) AS p_q20_suppkey "
    "FROM partsupp ps "
    "JOIN forest_parts fp ON fp.p_partkey = ps.ps_partkey "
    "JOIN qty_1994 q ON q.l_partkey = ps.ps_partkey "
    "AND q.l_suppkey = ps.ps_suppkey "
    "JOIN canada c ON c.s_suppkey = ps.ps_suppkey "
    "WHERE CAST(ps.ps_availqty AS BIGINT) * 200 > q.qty_cents"
)

Q2_BUILD_COLUMNS = [
    ("g_q2_key", "CAST(g_q2_key AS INTEGER)", 2),
    ("g_q2_acctbal_cents", "CAST(g_q2_acctbal_cents AS INTEGER)", 2),
    ("g_q2_packed", "CAST(g_q2_packed AS INTEGER)", 2),
    ("g_q2_partkey", "CAST(g_q2_partkey AS INTEGER)", 2),
]

Q2_PROBE_COLUMNS = [
    ("p_q2_key", "CAST(p_q2_key AS INTEGER)", 2),
]

# Q2 per-part European argmin closure: the filtered BRASS parts keep rows
# whose supplycost equals the minimum European partsupp cost for that part.
# The deterministic winner_key is shared by the build and probe exports.
Q2_WINNERS_CTE = (
    "filtered_parts AS ("
    "SELECT p_partkey, p_mfgr FROM part "
    "WHERE p_size = 15 AND p_type LIKE '%BRASS'), "
    "eu_suppliers AS ("
    "SELECT s.s_suppkey FROM supplier s "
    "JOIN nation n ON s.s_nationkey = n.n_nationkey "
    "JOIN region r ON n.n_regionkey = r.r_regionkey "
    "WHERE r.r_name = 'EUROPE'), "
    "eu_partsupp AS ("
    "SELECT ps.ps_partkey, ps.ps_suppkey, ps.ps_supplycost "
    "FROM partsupp ps "
    "JOIN filtered_parts fp ON fp.p_partkey = ps.ps_partkey "
    "JOIN eu_suppliers es ON es.s_suppkey = ps.ps_suppkey), "
    "min_cost AS ("
    "SELECT ps_partkey, MIN(ps_supplycost) AS min_cost "
    "FROM eu_partsupp GROUP BY ps_partkey), "
    "winners AS ("
    "SELECT ep.ps_partkey, ep.ps_suppkey, fp.p_mfgr, "
    "CAST(ROW_NUMBER() OVER (ORDER BY ep.ps_partkey, ep.ps_suppkey) "
    "AS INTEGER) AS winner_key "
    "FROM eu_partsupp ep "
    "JOIN min_cost mc ON mc.ps_partkey = ep.ps_partkey "
    "JOIN filtered_parts fp ON fp.p_partkey = ep.ps_partkey "
    "WHERE ep.ps_supplycost = mc.min_cost)"
)

Q2_BUILD_SQL = (
    "CREATE OR REPLACE TEMP TABLE q2_build AS WITH " + Q2_WINNERS_CTE + ", "
    "ranked_supplier AS ("
    "SELECT s_suppkey, "
    "CAST(ROW_NUMBER() OVER (ORDER BY s_name) - 1 AS INTEGER) AS name_rank "
    "FROM supplier), "
    "ranked_nation AS ("
    "SELECT n_nationkey, "
    "CAST(ROW_NUMBER() OVER (ORDER BY n_name) - 1 AS INTEGER) AS nation_rank "
    "FROM nation) "
    "SELECT CAST(w.winner_key AS INTEGER) AS g_q2_key, "
    "CAST(ROUND(s.s_acctbal * 100) AS INTEGER) AS g_q2_acctbal_cents, "
    "CAST(rs.name_rank * 200 + rn.nation_rank * 8 + "
    "(CAST(replace(w.p_mfgr, 'Manufacturer#', '') AS INTEGER) - 1) "
    "AS INTEGER) AS g_q2_packed, "
    "CAST(w.ps_partkey AS INTEGER) AS g_q2_partkey "
    "FROM winners w "
    "JOIN supplier s ON s.s_suppkey = w.ps_suppkey "
    "JOIN ranked_supplier rs ON rs.s_suppkey = s.s_suppkey "
    "JOIN ranked_nation rn ON rn.n_nationkey = s.s_nationkey"
)

Q2_PROBE_SQL = (
    "CREATE OR REPLACE TEMP TABLE q2_probe AS WITH " + Q2_WINNERS_CTE + " "
    "SELECT CAST(w.winner_key AS INTEGER) AS p_q2_key FROM winners w"
)

Q9_LINEITEM_SQL = (
    "CREATE OR REPLACE TEMP TABLE q9_lineitem AS "
    "WITH ranked_nation AS ("
    "SELECT n_nationkey, n_name, "
    "CAST(ROW_NUMBER() OVER (ORDER BY n_name) - 1 AS INTEGER) AS nation_rank "
    "FROM nation), "
    "base AS ("
    "SELECT l.l_orderkey, l.l_linenumber, "
    "CAST(EXTRACT(year FROM o.o_orderdate) AS INTEGER) AS o_year, "
    "l.l_extendedprice, l.l_discount, l.l_quantity, p.p_name, "
    "ps.ps_supplycost, s.s_nationkey "
    "FROM lineitem l "
    "JOIN orders o ON o.o_orderkey = l.l_orderkey "
    "JOIN part p ON p.p_partkey = l.l_partkey "
    "JOIN supplier s ON s.s_suppkey = l.l_suppkey "
    "JOIN partsupp ps ON ps.ps_partkey = l.l_partkey "
    "AND ps.ps_suppkey = l.l_suppkey) "
    "SELECT b.l_orderkey, b.l_linenumber, "
    "CAST(1 + rn.nation_rank * 8 + (1998 - b.o_year) AS INTEGER) "
    "AS l_q9_group_key, "
    "CAST(CASE WHEN b.p_name LIKE '%green%' THEN 1 ELSE 0 END AS INTEGER) "
    "AS l_q9_green, "
    "CAST(CAST(ROUND(b.l_extendedprice * 100) AS BIGINT) * "
    "(100 - CAST(ROUND(b.l_discount * 100) AS BIGINT)) - "
    "CAST(ROUND(b.ps_supplycost * 100) AS BIGINT) * "
    "CAST(ROUND(b.l_quantity * 100) AS BIGINT) AS DOUBLE) "
    "AS l_q9_amount_atoms "
    "FROM base b JOIN ranked_nation rn ON rn.n_nationkey = b.s_nationkey"
)

Q22_CUSTOMER_SQL = (
    "CREATE OR REPLACE TEMP TABLE q22_customer AS "
    "WITH base AS ("
    "SELECT c_custkey, substr(c_phone, 1, 2) AS cntrycode, c_acctbal "
    "FROM customer), "
    "avg_row AS ("
    "SELECT AVG(c_acctbal) AS avg_bal FROM base "
    "WHERE c_acctbal > 0.00 "
    "AND cntrycode IN ('13','31','23','29','30','18','17')) "
    "SELECT c_custkey, "
    "CAST(cntrycode AS INTEGER) AS c_cntrycode, "
    "CAST(ROUND(c_acctbal * 100) AS DOUBLE) AS c_acctbal_cents, "
    "CAST(CASE WHEN cntrycode IN ('13','31','23','29','30','18','17') "
    "AND c_acctbal > (SELECT avg_bal FROM avg_row) "
    "AND NOT EXISTS (SELECT 1 FROM orders o "
    "WHERE o.o_custkey = base.c_custkey "
    "AND o.o_orderdate >= DATE '1993-01-01' "
    "AND o.o_orderdate < DATE '1994-01-01') "
    "THEN 1 ELSE 0 END AS INTEGER) AS c_q22_qualifies "
    "FROM base"
)

# Q17 inputs: part build filtered to Brand#23 / MED BOX; lineitem carries
# the per-part 0.2*avg(quantity) threshold predicate flag and exact cents.
Q17_PART_COLUMNS = [
    ("p_partkey", "CAST(p_partkey AS INTEGER)", 2),
    ("p_q17_match",
     "CAST(CASE WHEN p_brand = 'Brand#23' AND p_container = 'MED BOX' "
     "THEN 1 ELSE 0 END AS INTEGER)", 2),
]

Q17_LINEITEM_COLUMNS = [
    ("l_partkey", "CAST(l_partkey AS INTEGER)", 2),
    ("l_q17_qualifies", "CAST(l_q17_qualifies AS INTEGER)", 2),
    ("l_extendedprice_cents", "CAST(l_extendedprice_cents AS DOUBLE)", 1),
]

Q7_ORDERS_COLUMNS = [
    ("o_orderkey", "CAST(o_orderkey AS INTEGER)", 2),
    ("o_cust_side", "CAST(o_cust_side AS INTEGER)", 2),
]

Q7_LINEITEM_COLUMNS = [
    ("l_orderkey", "CAST(l_orderkey AS INTEGER)", 2),
    ("l_shipdate", "CAST(l_shipdate AS INTEGER)", 2),
    ("l_supp_in_scope", "CAST(l_supp_in_scope AS INTEGER)", 2),
    ("l_rev_fr_1995", "CAST(l_rev_fr_1995 AS DOUBLE)", 1),
    ("l_rev_fr_1996", "CAST(l_rev_fr_1996 AS DOUBLE)", 1),
    ("l_rev_de_1995", "CAST(l_rev_de_1995 AS DOUBLE)", 1),
    ("l_rev_de_1996", "CAST(l_rev_de_1996 AS DOUBLE)", 1),
    ("l_q7_qualifies",
     "CAST(CASE WHEN l_shipdate >= 9131 AND l_shipdate < 9862 "
     "AND l_supp_in_scope = 1 THEN 1 ELSE 0 END AS INTEGER)", 2),
]

Q8_ORDERS_COLUMNS = [
    ("o_orderkey", "CAST(o_orderkey AS INTEGER)", 2),
    ("o_orderdate", "CAST(o_orderdate AS INTEGER)", 2),
    ("o_year", "CAST(o_year AS INTEGER)", 2),
    ("o_america_flag", "CAST(o_america_flag AS INTEGER)", 2),
]

Q8_LINEITEM_COLUMNS = [
    ("l_orderkey", "CAST(l_orderkey AS INTEGER)", 2),
    ("l_part_type_flag", "CAST(l_part_type_flag AS INTEGER)", 2),
    ("l_brazil_indicator", "CAST(l_brazil_indicator AS DOUBLE)", 1),
    ("l_extendedprice", "CAST(l_extendedprice AS DOUBLE)", 1),
    ("l_discount", "CAST(l_discount AS DOUBLE)", 1),
]

Q12_LINEITEM_COLUMNS = [
    ("l_orderkey", "CAST(l_orderkey AS INTEGER)", 2),
    ("l_shipmode_class",
     "CAST(CASE WHEN l_shipmode = 'MAIL' THEN 1 "
     "WHEN l_shipmode = 'SHIP' THEN 2 ELSE 0 END AS INTEGER)", 2),
    ("l_mail_indicator",
     "CAST(CASE WHEN l_shipmode = 'MAIL' THEN 1.0 ELSE 0.0 END AS DOUBLE)", 1),
    ("l_ship_indicator",
     "CAST(CASE WHEN l_shipmode = 'SHIP' THEN 1.0 ELSE 0.0 END AS DOUBLE)", 1),
    ("l_shipdate", "CAST(l_shipdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("l_commitdate", "CAST(l_commitdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("l_receiptdate", "CAST(l_receiptdate - DATE '1970-01-01' AS INTEGER)", 2),
    ("l_q12_qualifies",
     "CAST(CASE WHEN l_shipmode IN ('MAIL','SHIP') "
     "AND l_receiptdate >= DATE '1994-01-01' "
     "AND l_commitdate < l_receiptdate "
     "AND l_shipdate < l_commitdate THEN 1 ELSE 0 END AS INTEGER)", 2),
]


def export_columns(con, path, columns, table, chunk_rows=200000,
                   cluster=None, cluster_tiebreak=True):
    """Export one table with a temporary column list."""
    rows = con.execute(f"SELECT count(*) FROM {table}").fetchone()[0]
    saved = list(COLUMNS)
    COLUMNS[:] = columns
    try:
        total = export_binary(con, path, rows, chunk_rows, cluster=cluster,
                              table=table, cluster_tiebreak=cluster_tiebreak)
    finally:
        COLUMNS[:] = saved
    return rows, total


def export_orders(con, path, chunk_rows=200000):
    """The build side of the join: one row per order, in key order."""
    return export_columns(con, path, ORDERS_COLUMNS, "orders", chunk_rows,
                          cluster="o_orderkey")


def export_parquet(con, path):
    select = ", ".join(
        f"{expr} AS {name}" if name != expr else expr for name, expr, _ in COLUMNS
    )
    con.execute(f"COPY (SELECT {select} FROM lineitem) TO '{path}' (FORMAT PARQUET)")
    return path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--scale", default="0.1")
    parser.add_argument("--out", default=None)
    parser.add_argument("--parquet")
    parser.add_argument("--database", default=":memory:")
    parser.add_argument("--orders-parquet", default=None)
    parser.add_argument("--orders-out", default=None,
                        help="also export the orders table to this path")
    parser.add_argument("--full-orders-out", default=None,
                        help="export orders with o_custkey for full TPC-H Q3")
    parser.add_argument("--full-orders-parquet", default=None,
                        help="parquet mirror for --full-orders-out")
    parser.add_argument("--customer-out", default=None,
                        help="export customer(c_custkey, c_mktsegment)")
    parser.add_argument("--customer-parquet", default=None,
                        help="parquet mirror for --customer-out")
    parser.add_argument("--q4-orders-out", default=None,
                        help="export orders(orderkey, orderdate, priority) for TPC-H Q4")
    parser.add_argument("--q4-orders-parquet", default=None,
                        help="parquet mirror for --q4-orders-out")
    parser.add_argument("--q4-lineitem-out", default=None,
                        help="export lineitem(orderkey, commitdate, receiptdate) for TPC-H Q4")
    parser.add_argument("--q4-lineitem-parquet", default=None,
                        help="parquet mirror for --q4-lineitem-out")
    parser.add_argument("--q14-part-out", default=None,
                        help="export part(partkey, type prefix) for TPC-H Q14")
    parser.add_argument("--q14-part-parquet", default=None,
                        help="parquet mirror for --q14-part-out")
    parser.add_argument("--q14-lineitem-out", default=None,
                        help="export lineitem(partkey, shipdate, price cents, discount percent, qualification flag) for TPC-H Q14")
    parser.add_argument("--q14-lineitem-parquet", default=None,
                        help="parquet mirror for --q14-lineitem-out")
    parser.add_argument("--q15-supplier-out", default=None,
                        help="export supplier(s_suppkey) for TPC-H Q15")
    parser.add_argument("--q15-supplier-parquet", default=None,
                        help="parquet mirror for --q15-supplier-out")
    parser.add_argument("--q15-lineitem-out", default=None,
                        help="export lineitem(suppkey, shipdate, price cents, discount percent, qualification flag) for TPC-H Q15")
    parser.add_argument("--q15-lineitem-parquet", default=None,
                        help="parquet mirror for --q15-lineitem-out")
    parser.add_argument("--q10-customer-parquet", default=None,
                        help="export customer attributes plus nation name for TPC-H Q10")
    parser.add_argument("--q10-nation-parquet", default=None,
                        help="export nation keys/names for TPC-H Q10")
    parser.add_argument("--q10-lineitem-out", default=None,
                        help="export lineitem(orderkey, returnflag code, price cents, discount percent) for TPC-H Q10")
    parser.add_argument("--q10-lineitem-parquet", default=None,
                        help="parquet mirror for --q10-lineitem-out")
    parser.add_argument("--q19-part-out", default=None,
                        help="export part(partkey, brand digits, container prefix, size) for TPC-H Q19")
    parser.add_argument("--q19-part-parquet", default=None,
                        help="parquet mirror for --q19-part-out")
    parser.add_argument("--q19-lineitem-out", default=None,
                        help="export lineitem Q19 branch columns plus row-local qualification flag")
    parser.add_argument("--q19-lineitem-parquet", default=None,
                        help="parquet mirror for --q19-lineitem-out")
    parser.add_argument("--q22-country-out", default=None,
                        help="export the seven Q22 country-code build rows")
    parser.add_argument("--q22-customer-out", default=None,
                        help="export Q22 customer country code, balance cents and qualification flag")
    parser.add_argument("--q22-customer-parquet", default=None,
                        help="raw customer mirror (custkey, phone, acctbal) for standard Q22 SQL")
    parser.add_argument("--q22-orders-parquet", default=None,
                        help="raw orders mirror (custkey, orderdate) for standard Q22 SQL")
    parser.add_argument("--q9-group-out", default=None,
                        help="export Q9 nation-rank and year group keys")
    parser.add_argument("--q9-lineitem-out", default=None,
                        help="export Q9 lineitem group key, green flag and exact scale-10000 profit atoms")
    parser.add_argument("--q9-part-parquet", default=None,
                        help="raw part mirror (partkey, name) for standard Q9 SQL")
    parser.add_argument("--q9-supplier-parquet", default=None,
                        help="raw supplier mirror (suppkey, nationkey) for standard Q9 SQL")
    parser.add_argument("--q9-lineitem-parquet", default=None,
                        help="raw lineitem mirror for standard Q9 SQL")
    parser.add_argument("--q9-partsupp-parquet", default=None,
                        help="raw partsupp mirror for standard Q9 SQL")
    parser.add_argument("--q9-orders-parquet", default=None,
                        help="raw orders mirror (orderkey, orderdate) for standard Q9 SQL")
    parser.add_argument("--q9-nation-parquet", default=None,
                        help="raw nation mirror (nationkey, name) for standard Q9 SQL")
    parser.add_argument("--q16-group-out", default=None,
                        help="export Q16 dense brand/type/size group rows with carried labels")
    parser.add_argument("--q16-probe-out", default=None,
                        help="export Q16 distinct (group, supplier) probe pairs")
    parser.add_argument("--q16-part-parquet", default=None,
                        help="raw part mirror (partkey, brand, type, size) for standard Q16 SQL")
    parser.add_argument("--q16-supplier-parquet", default=None,
                        help="raw supplier mirror (suppkey, comment) for standard Q16 SQL")
    parser.add_argument("--q16-partsupp-parquet", default=None,
                        help="raw partsupp mirror (partkey, suppkey) for standard Q16 SQL")
    parser.add_argument("--q21-build-out", default=None,
                        help="export Q21 Saudi supplier build keys with lexicographic name ranks")
    parser.add_argument("--q21-probe-out", default=None,
                        help="export Q21 qualifying late lineitem supplier keys")
    parser.add_argument("--q21-lineitem-parquet", default=None,
                        help="raw lineitem mirror (orderkey, suppkey, commitdate, receiptdate) for standard Q21 SQL")
    parser.add_argument("--q21-orders-parquet", default=None,
                        help="raw orders mirror (orderkey, orderstatus) for standard Q21 SQL")
    parser.add_argument("--q21-supplier-parquet", default=None,
                        help="raw supplier mirror (suppkey, name, nationkey) for standard Q21 SQL")
    parser.add_argument("--q21-nation-parquet", default=None,
                        help="raw nation mirror (nationkey, name) for standard Q21 SQL")
    parser.add_argument("--q20-build-out", default=None,
                        help="export Q20 Canadian supplier build keys with name and address ranks")
    parser.add_argument("--q20-probe-out", default=None,
                        help="export Q20 distinct Canadian supplier keys passing the forest/quantity threshold")
    parser.add_argument("--q20-part-parquet", default=None,
                        help="raw part mirror (partkey, name) for standard Q20 SQL")
    parser.add_argument("--q20-supplier-parquet", default=None,
                        help="raw supplier mirror (suppkey, name, address, nationkey) for standard Q20 SQL")
    parser.add_argument("--q20-nation-parquet", default=None,
                        help="raw nation mirror (nationkey, name) for standard Q20 SQL")
    parser.add_argument("--q20-partsupp-parquet", default=None,
                        help="raw partsupp mirror (partkey, suppkey, availqty) for standard Q20 SQL")
    parser.add_argument("--q20-lineitem-parquet", default=None,
                        help="raw lineitem mirror (partkey, suppkey, shipdate, quantity) for standard Q20 SQL")
    parser.add_argument("--q2-build-out", default=None,
                        help="export Q2 per-part European argmin winner build with packed ranks")
    parser.add_argument("--q2-probe-out", default=None,
                        help="export Q2 deterministic winner keys for the generic COUNT join")
    parser.add_argument("--q2-part-parquet", default=None,
                        help="raw part mirror (partkey, size, type, mfgr) for standard Q2 SQL")
    parser.add_argument("--q2-supplier-parquet", default=None,
                        help="raw supplier mirror (suppkey, name, address, nationkey, phone, acctbal, comment) for standard Q2 SQL")
    parser.add_argument("--q2-nation-parquet", default=None,
                        help="raw nation mirror (nationkey, name, regionkey) for standard Q2 SQL")
    parser.add_argument("--q2-region-parquet", default=None,
                        help="raw region mirror (regionkey, name) for standard Q2 SQL")
    parser.add_argument("--q2-partsupp-parquet", default=None,
                        help="raw partsupp mirror (partkey, suppkey, supplycost) for standard Q2 SQL")
    parser.add_argument("--q12-orders-out", default=None,
                        help="export orders(orderkey, orderdate days, priority first char) for TPC-H Q12")
    parser.add_argument("--q12-orders-parquet", default=None,
                        help="parquet mirror for --q12-orders-out")
    parser.add_argument("--q12-lineitem-out", default=None,
                        help="export lineitem Q12 dates/shipmode columns clustered by orderkey")
    parser.add_argument("--q12-lineitem-parquet", default=None,
                        help="parquet mirror for --q12-lineitem-out")
    parser.add_argument("--q18-orders-out", default=None,
                        help="export Q18 orders with custkey/orderdate/totalprice clustered by orderkey")
    parser.add_argument("--q18-orders-parquet", default=None,
                        help="raw orders mirror for standard Q18 SQL")
    parser.add_argument("--q18-lineitem-out", default=None,
                        help="export Q18 lineitem orderkey/quantity cents clustered by orderkey")
    parser.add_argument("--q18-lineitem-parquet", default=None,
                        help="raw lineitem mirror for standard Q18 SQL")
    parser.add_argument("--q11-part-out", default=None,
                        help="export Q11 part keys clustered by p_partkey")
    parser.add_argument("--q11-partsupp-out", default=None,
                        help="export Q11 partsupp German flag and value atoms clustered by partkey/suppkey")
    parser.add_argument("--q11-partsupp-parquet", default=None,
                        help="raw partsupp mirror for standard Q11 SQL")
    parser.add_argument("--q11-supplier-parquet", default=None,
                        help="raw supplier key/nation mirror for standard Q11 SQL")
    parser.add_argument("--q11-nation-parquet", default=None,
                        help="raw nation key/name mirror for standard Q11 SQL")
    parser.add_argument("--q5-orders-out", default=None,
                        help="export Q5 orders with composite order-nation key and ASIA flag")
    parser.add_argument("--q5-lineitem-out", default=None,
                        help="export Q5 lineitem with composite order-nation key and exact revenue atoms")
    parser.add_argument("--q17-part-out", default=None,
                        help="export Q17 part keys with Brand#23/MED BOX flag")
    parser.add_argument("--q17-part-parquet", default=None,
                        help="raw part mirror (partkey, brand, container) for standard Q17 SQL")
    parser.add_argument("--q17-lineitem-out", default=None,
                        help="export Q17 lineitem partkey, threshold flag and price cents")
    parser.add_argument("--q17-lineitem-parquet", default=None,
                        help="raw lineitem mirror (partkey, quantity, extendedprice) for standard Q17 SQL")
    parser.add_argument("--q13-customer-out", default=None,
                        help="export Q13 customer keys clustered by c_custkey")
    parser.add_argument("--q13-orders-out", default=None,
                        help="export Q13 orders clustered by o_custkey with comment qualification flag")
    parser.add_argument("--q13-orders-parquet", default=None,
                        help="raw orders mirror (orderkey, custkey, comment) for standard Q13 SQL")
    parser.add_argument("--q7-orders-out", default=None,
                        help="export Q7 orders with France/Germany customer side clustered by orderkey")
    parser.add_argument("--q7-lineitem-out", default=None,
                        help="export Q7 lineitem shipdate/supplier flag, four exact revenue columns and qualification flag")
    parser.add_argument("--q7-lineitem-parquet", default=None,
                        help="raw lineitem mirror for standard Q7 SQL")
    parser.add_argument("--q8-orders-out", default=None,
                        help="export Q8 orders with America-region flag and year clustered by orderkey")
    parser.add_argument("--q8-lineitem-out", default=None,
                        help="export Q8 lineitem part-type flag and Brazil indicator clustered by orderkey")
    parser.add_argument("--q8-lineitem-parquet", default=None,
                        help="parquet mirror for --q8-lineitem-out")
    parser.add_argument("--q8-part-parquet", default=None,
                        help="export part keys/types for Q8 SQL")
    parser.add_argument("--q8-supplier-parquet", default=None,
                        help="export supplier keys/nation keys for Q8 SQL")
    parser.add_argument("--q8-nation-parquet", default=None,
                        help="export nation keys/names/region keys for Q8 SQL")
    parser.add_argument("--q8-region-parquet", default=None,
                        help="export region keys/names for Q8 SQL")
    parser.add_argument("--cluster", default=None,
                        help="ORDER BY this column in every column export")
    args = parser.parse_args()

    con = duckdb.connect(args.database)
    rows = load_table(con, args.scale)
    message = ""
    if args.out:
        total = export_binary(con, args.out, rows, cluster=args.cluster)
        message = f"binary: {args.out} rows={rows} bytes={total[1]}"
    if args.orders_parquet:
        con.execute(f"COPY (SELECT CAST(o_orderkey AS INTEGER) AS o_orderkey, "
                    f"CAST(o_orderdate - DATE '1970-01-01' AS INTEGER) AS o_orderdate, "
                    f"CAST(o_shippriority AS INTEGER) AS o_shippriority "
                    f"FROM orders) TO '{args.orders_parquet}' (FORMAT PARQUET)")
        message += f" orders_parquet: {args.orders_parquet}"
    if args.orders_out:
        order_rows, order_total = export_orders(con, args.orders_out)
        message += (f" orders: {args.orders_out} rows={order_rows} "
                    f"bytes={order_total[1]}")
    if args.full_orders_out:
        full_rows, full_total = export_columns(
            con, args.full_orders_out, FULL_ORDERS_COLUMNS, "orders",
            cluster="o_orderkey")
        message += (f" full_orders: {args.full_orders_out} rows={full_rows} "
                    f"bytes={full_total[1]}")
    if args.full_orders_parquet:
        con.execute(f"COPY (SELECT CAST(o_orderkey AS INTEGER) AS o_orderkey, "
                    f"CAST(o_custkey AS INTEGER) AS o_custkey, "
                    f"CAST(o_orderdate - DATE '1970-01-01' AS INTEGER) AS o_orderdate, "
                    f"CAST(o_shippriority AS INTEGER) AS o_shippriority "
                    f"FROM orders) TO '{args.full_orders_parquet}' "
                    f"(FORMAT PARQUET)")
        message += f" full_orders_parquet: {args.full_orders_parquet}"
    if args.customer_out:
        customer_rows, customer_total = export_columns(
            con, args.customer_out, CUSTOMER_COLUMNS, "customer")
        message += (f" customer: {args.customer_out} rows={customer_rows} "
                    f"bytes={customer_total[1]}")
    if args.customer_parquet:
        con.execute(
            f"COPY (SELECT CAST(c_custkey AS INTEGER) AS c_custkey, "
            f"CAST(c_mktsegment AS VARCHAR) AS c_mktsegment "
            f"FROM customer) TO '{args.customer_parquet}' (FORMAT PARQUET)")
        message += f" customer_parquet: {args.customer_parquet}"
    if args.q4_orders_out:
        q4_rows, q4_total = export_columns(
            con, args.q4_orders_out, Q4_ORDERS_COLUMNS, "orders",
            cluster="o_orderkey")
        message += (f" q4_orders: {args.q4_orders_out} rows={q4_rows} "
                    f"bytes={q4_total[1]}")
    if args.q4_orders_parquet:
        con.execute(
            f"COPY (SELECT CAST(o_orderkey AS INTEGER) AS o_orderkey, "
            f"CAST(o_orderdate - DATE '1970-01-01' AS INTEGER) AS o_orderdate, "
            f"CAST(ASCII(substr(o_orderpriority, 1, 1)) AS INTEGER) AS o_orderpriority "
            f"FROM orders) TO '{args.q4_orders_parquet}' (FORMAT PARQUET)")
        message += f" q4_orders_parquet: {args.q4_orders_parquet}"
    if args.q4_lineitem_out:
        q4_rows, q4_total = export_columns(
            con, args.q4_lineitem_out, Q4_LINEITEM_COLUMNS, "lineitem",
            cluster="l_orderkey")
        message += (f" q4_lineitem: {args.q4_lineitem_out} rows={q4_rows} "
                    f"bytes={q4_total[1]}")
    if args.q4_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_orderkey AS INTEGER) AS l_orderkey, "
            f"CAST(l_commitdate - DATE '1970-01-01' AS INTEGER) AS l_commitdate, "
            f"CAST(l_receiptdate - DATE '1970-01-01' AS INTEGER) AS l_receiptdate "
            f"FROM lineitem) TO '{args.q4_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q4_lineitem_parquet: {args.q4_lineitem_parquet}"
    if args.q14_part_out:
        q14_rows, q14_total = export_columns(
            con, args.q14_part_out, Q14_PART_COLUMNS, "part",
            cluster="p_partkey")
        message += (f" q14_part: {args.q14_part_out} rows={q14_rows} "
                    f"bytes={q14_total[1]}")
    if args.q14_part_parquet:
        con.execute(
            f"COPY (SELECT CAST(p_partkey AS INTEGER) AS p_partkey, "
            f"CAST(p_type AS VARCHAR) AS p_type FROM part) TO "
            f"'{args.q14_part_parquet}' (FORMAT PARQUET)")
        message += f" q14_part_parquet: {args.q14_part_parquet}"
    if args.q14_lineitem_out:
        q14_rows, q14_total = export_columns(
            con, args.q14_lineitem_out, Q14_LINEITEM_COLUMNS, "lineitem",
            cluster="l_partkey")
        message += (f" q14_lineitem: {args.q14_lineitem_out} rows={q14_rows} "
                    f"bytes={q14_total[1]}")
    if args.q14_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_partkey AS INTEGER) AS l_partkey, "
            f"CAST(l_shipdate - DATE '1970-01-01' AS INTEGER) AS l_shipdate, "
            f"CAST(l_extendedprice AS DOUBLE) AS l_extendedprice, "
            f"CAST(l_discount AS DOUBLE) AS l_discount "
            f"FROM lineitem) TO '{args.q14_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q14_lineitem_parquet: {args.q14_lineitem_parquet}"
    if args.q15_supplier_out:
        q15_rows, q15_total = export_columns(
            con, args.q15_supplier_out, Q15_SUPPLIER_COLUMNS, "supplier",
            cluster="s_suppkey")
        message += (f" q15_supplier: {args.q15_supplier_out} rows={q15_rows} "
                    f"bytes={q15_total[1]}")
    if args.q15_supplier_parquet:
        con.execute(
            f"COPY (SELECT CAST(s_suppkey AS INTEGER) AS s_suppkey, "
            f"s_name, s_address, s_phone FROM supplier) TO "
            f"'{args.q15_supplier_parquet}' (FORMAT PARQUET)")
        message += f" q15_supplier_parquet: {args.q15_supplier_parquet}"
    if args.q15_lineitem_out:
        q15_rows, q15_total = export_columns(
            con, args.q15_lineitem_out, Q15_LINEITEM_COLUMNS, "lineitem",
            cluster="l_suppkey")
        message += (f" q15_lineitem: {args.q15_lineitem_out} rows={q15_rows} "
                    f"bytes={q15_total[1]}")
    if args.q15_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_suppkey AS INTEGER) AS l_suppkey, "
            f"CAST(l_shipdate - DATE '1970-01-01' AS INTEGER) AS l_shipdate, "
            f"CAST(l_extendedprice AS DOUBLE) AS l_extendedprice, "
            f"CAST(l_discount AS DOUBLE) AS l_discount "
            f"FROM lineitem) TO '{args.q15_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q15_lineitem_parquet: {args.q15_lineitem_parquet}"
    if args.q10_customer_parquet:
        con.execute(
            f"COPY (SELECT c_custkey, c_name, c_address, c_phone, c_acctbal, "
            f"c_comment, c_nationkey FROM customer) "
            f"TO '{args.q10_customer_parquet}' (FORMAT PARQUET)")
        message += f" q10_customer_parquet: {args.q10_customer_parquet}"
    if args.q10_nation_parquet:
        con.execute(
            f"COPY (SELECT n_nationkey, n_name FROM nation) "
            f"TO '{args.q10_nation_parquet}' (FORMAT PARQUET)")
        message += f" q10_nation_parquet: {args.q10_nation_parquet}"
    if args.q10_lineitem_out:
        q10_rows, q10_total = export_columns(
            con, args.q10_lineitem_out, Q10_LINEITEM_COLUMNS, "lineitem",
            cluster="l_orderkey")
        message += (f" q10_lineitem: {args.q10_lineitem_out} rows={q10_rows} "
                    f"bytes={q10_total[1]}")
    if args.q10_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_orderkey AS INTEGER) AS l_orderkey, "
            f"CAST(l_returnflag AS VARCHAR) AS l_returnflag, "
            f"CAST(l_extendedprice AS DOUBLE) AS l_extendedprice, "
            f"CAST(l_discount AS DOUBLE) AS l_discount "
            f"FROM lineitem) TO '{args.q10_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q10_lineitem_parquet: {args.q10_lineitem_parquet}"
    if args.q19_part_out:
        q19_rows, q19_total = export_columns(
            con, args.q19_part_out, Q19_PART_COLUMNS, "part",
            cluster="p_partkey")
        message += (f" q19_part: {args.q19_part_out} rows={q19_rows} "
                    f"bytes={q19_total[1]}")
    if args.q19_part_parquet:
        con.execute(
            f"COPY (SELECT CAST(p_partkey AS INTEGER) AS p_partkey, "
            f"p_brand, p_container, CAST(p_size AS INTEGER) AS p_size "
            f"FROM part) TO '{args.q19_part_parquet}' (FORMAT PARQUET)")
        message += f" q19_part_parquet: {args.q19_part_parquet}"
    if args.q19_lineitem_out:
        con.execute(Q19_LINEITEM_SQL)
        q19_rows, q19_total = export_columns(
            con, args.q19_lineitem_out, Q19_LINEITEM_COLUMNS, "q19_lineitem",
            cluster="l_partkey, l_orderkey, l_linenumber",
            cluster_tiebreak=False)
        con.execute("DROP TABLE q19_lineitem")
        message += (f" q19_lineitem: {args.q19_lineitem_out} rows={q19_rows} "
                    f"bytes={q19_total[1]}")
    if args.q19_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_partkey AS INTEGER) AS l_partkey, "
            f"CAST(l_quantity AS DOUBLE) AS l_quantity, "
            f"CAST(l_extendedprice AS DOUBLE) AS l_extendedprice, "
            f"CAST(l_discount AS DOUBLE) AS l_discount, "
            f"CAST(l_shipmode AS VARCHAR) AS l_shipmode, "
            f"CAST(l_shipinstruct AS VARCHAR) AS l_shipinstruct "
            f"FROM lineitem) TO '{args.q19_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q19_lineitem_parquet: {args.q19_lineitem_parquet}"
    if args.q12_orders_out:
        q12_rows, q12_total = export_columns(
            con, args.q12_orders_out, Q12_ORDERS_COLUMNS, "orders",
            cluster="o_orderkey")
        message += (f" q12_orders: {args.q12_orders_out} rows={q12_rows} "
                    f"bytes={q12_total[1]}")
    if args.q12_orders_parquet:
        con.execute(
            f"COPY (SELECT CAST(o_orderkey AS INTEGER) AS o_orderkey, "
            f"CAST(o_orderdate AS DATE) AS o_orderdate, "
            f"CAST(o_orderpriority AS VARCHAR) AS o_orderpriority "
            f"FROM orders) TO '{args.q12_orders_parquet}' (FORMAT PARQUET)")
        message += f" q12_orders_parquet: {args.q12_orders_parquet}"
    if args.q12_lineitem_out:
        q12_rows, q12_total = export_columns(
            con, args.q12_lineitem_out, Q12_LINEITEM_COLUMNS, "lineitem",
            cluster="l_orderkey")
        message += (f" q12_lineitem: {args.q12_lineitem_out} rows={q12_rows} "
                    f"bytes={q12_total[1]}")
    if args.q12_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_orderkey AS INTEGER) AS l_orderkey, "
            f"CAST(l_shipmode AS VARCHAR) AS l_shipmode, "
            f"CAST(l_shipdate AS DATE) AS l_shipdate, "
            f"CAST(l_commitdate AS DATE) AS l_commitdate, "
            f"CAST(l_receiptdate AS DATE) AS l_receiptdate "
            f"FROM lineitem) TO '{args.q12_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q12_lineitem_parquet: {args.q12_lineitem_parquet}"
    if args.q18_orders_out:
        q18_rows, q18_total = export_columns(
            con, args.q18_orders_out, Q18_ORDERS_COLUMNS, "orders",
            cluster="o_orderkey")
        message += (f" q18_orders: {args.q18_orders_out} rows={q18_rows} "
                    f"bytes={q18_total[1]}")
    if args.q18_orders_parquet:
        con.execute(
            f"COPY (SELECT CAST(o_orderkey AS INTEGER) AS o_orderkey, "
            f"CAST(o_custkey AS INTEGER) AS o_custkey, "
            f"CAST(o_orderdate - DATE '1970-01-01' AS INTEGER) AS o_orderdate, "
            f"CAST(o_totalprice AS DECIMAL(15,2)) AS o_totalprice FROM orders) TO "
            f"'{args.q18_orders_parquet}' (FORMAT PARQUET)")
        message += f" q18_orders_parquet: {args.q18_orders_parquet}"
    if args.q18_lineitem_out:
        q18_rows, q18_total = export_columns(
            con, args.q18_lineitem_out, Q18_LINEITEM_COLUMNS, "lineitem",
            cluster="l_orderkey")
        message += (f" q18_lineitem: {args.q18_lineitem_out} rows={q18_rows} "
                    f"bytes={q18_total[1]}")
    if args.q18_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_orderkey AS INTEGER) AS l_orderkey, "
            f"CAST(l_quantity AS DECIMAL(15,2)) AS l_quantity FROM lineitem) TO "
            f"'{args.q18_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q18_lineitem_parquet: {args.q18_lineitem_parquet}"
    if args.q11_part_out:
        q11_rows, q11_total = export_columns(
            con, args.q11_part_out, Q11_PART_COLUMNS, "part",
            cluster="p_partkey")
        message += (f" q11_part: {args.q11_part_out} rows={q11_rows} "
                    f"bytes={q11_total[1]}")
    if args.q11_partsupp_out:
        con.execute(
            "CREATE TEMP TABLE q11_partsupp AS "
            "SELECT ps.ps_partkey AS ps_partkey, "
            "ps.ps_suppkey AS ps_suppkey, "
            "CAST(CASE WHEN n.n_name = 'GERMANY' THEN 1 ELSE 0 END AS INTEGER) "
            "AS ps_german, "
            "CAST(ROUND(ps.ps_supplycost * ps.ps_availqty * 100) AS DOUBLE) "
            "AS ps_value_atoms "
            "FROM partsupp ps "
            "JOIN supplier s ON ps.ps_suppkey = s.s_suppkey "
            "JOIN nation n ON s.s_nationkey = n.n_nationkey")
        q11_rows, q11_total = export_columns(
            con, args.q11_partsupp_out, Q11_PARTSUPP_COLUMNS, "q11_partsupp",
            cluster="ps_partkey, ps_suppkey", cluster_tiebreak=False)
        message += (f" q11_partsupp: {args.q11_partsupp_out} rows={q11_rows} "
                    f"bytes={q11_total[1]}")
    if args.q11_partsupp_parquet:
        con.execute(
            f"COPY (SELECT CAST(ps_partkey AS INTEGER) AS ps_partkey, "
            f"CAST(ps_suppkey AS INTEGER) AS ps_suppkey, "
            f"CAST(ps_supplycost AS DECIMAL(15,2)) AS ps_supplycost, "
            f"CAST(ps_availqty AS INTEGER) AS ps_availqty FROM partsupp) TO "
            f"'{args.q11_partsupp_parquet}' (FORMAT PARQUET)")
        message += f" q11_partsupp_parquet: {args.q11_partsupp_parquet}"
    if args.q11_supplier_parquet:
        con.execute(
            f"COPY (SELECT CAST(s_suppkey AS INTEGER) AS s_suppkey, "
            f"CAST(s_nationkey AS INTEGER) AS s_nationkey FROM supplier) TO "
            f"'{args.q11_supplier_parquet}' (FORMAT PARQUET)")
        message += f" q11_supplier_parquet: {args.q11_supplier_parquet}"
    if args.q11_nation_parquet:
        con.execute(
            f"COPY (SELECT CAST(n_nationkey AS INTEGER) AS n_nationkey, "
            f"CAST(n_name AS VARCHAR) AS n_name FROM nation) TO "
            f"'{args.q11_nation_parquet}' (FORMAT PARQUET)")
        message += f" q11_nation_parquet: {args.q11_nation_parquet}"
    if args.q5_orders_out:
        q5_orders_table = (
            "(SELECT o.o_orderkey AS o_orderkey, "
            "o.o_orderdate - DATE '1970-01-01' AS o_orderdate, "
            "c.c_nationkey AS c_nationkey, "
            "CASE WHEN r.r_name = 'ASIA' THEN 1 ELSE 0 END AS o_cust_asia "
            "FROM orders o JOIN customer c ON o.o_custkey = c.c_custkey "
            "JOIN nation n ON c.c_nationkey = n.n_nationkey "
            "JOIN region r ON n.n_regionkey = r.r_regionkey) AS q5_orders"
        )
        q5_rows, q5_total = export_columns(
            con, args.q5_orders_out, Q5_ORDERS_COLUMNS, q5_orders_table,
            cluster="o_orderkey", cluster_tiebreak=False)
        message += (f" q5_orders: {args.q5_orders_out} rows={q5_rows} "
                    f"bytes={q5_total[1]}")
    if args.q5_lineitem_out:
        q5_lineitem_table = (
            "(SELECT l.l_orderkey AS l_orderkey, "
            "l.l_linenumber AS l_linenumber, "
            "l.l_suppkey AS l_suppkey, "
            "s.s_nationkey AS l_supp_nation, "
            "l.l_extendedprice AS l_extendedprice, "
            "l.l_discount AS l_discount "
            "FROM lineitem l JOIN supplier s ON l.l_suppkey = s.s_suppkey) "
            "AS q5_lineitem"
        )
        q5_rows, q5_total = export_columns(
            con, args.q5_lineitem_out, Q5_LINEITEM_COLUMNS, q5_lineitem_table,
            cluster="l_orderkey, l_supp_nation, l_suppkey, l_linenumber",
            cluster_tiebreak=False)
        message += (f" q5_lineitem: {args.q5_lineitem_out} rows={q5_rows} "
                    f"bytes={q5_total[1]}")
    if args.q17_part_out:
        q17_rows, q17_total = export_columns(
            con, args.q17_part_out, Q17_PART_COLUMNS, "part",
            cluster="p_partkey", cluster_tiebreak=False)
        message += (f" q17_part: {args.q17_part_out} rows={q17_rows} "
                    f"bytes={q17_total[1]}")
    if args.q17_part_parquet:
        con.execute(
            f"COPY (SELECT CAST(p_partkey AS INTEGER) AS p_partkey, "
            f"CAST(p_brand AS VARCHAR) AS p_brand, "
            f"CAST(p_container AS VARCHAR) AS p_container FROM part) TO "
            f"'{args.q17_part_parquet}' (FORMAT PARQUET)")
        message += f" q17_part_parquet: {args.q17_part_parquet}"
    if args.q17_lineitem_out:
        con.execute(
            "CREATE OR REPLACE TEMP TABLE q17_lineitem AS "
            "SELECT l.l_partkey AS l_partkey, "
            "l.l_orderkey AS l_orderkey, "
            "l.l_linenumber AS l_linenumber, "
            "CAST(CASE WHEN l.l_quantity < 0.2 * "
            "AVG(l.l_quantity) OVER (PARTITION BY l.l_partkey) "
            "THEN 1 ELSE 0 END AS INTEGER) AS l_q17_qualifies, "
            "CAST(ROUND(l.l_extendedprice * 100) AS DOUBLE) "
            "AS l_extendedprice_cents "
            "FROM lineitem l")
        q17_rows, q17_total = export_columns(
            con, args.q17_lineitem_out, Q17_LINEITEM_COLUMNS, "q17_lineitem",
            cluster="l_partkey, l_orderkey, l_linenumber",
            cluster_tiebreak=False)
        con.execute("DROP TABLE q17_lineitem")
        message += (f" q17_lineitem: {args.q17_lineitem_out} rows={q17_rows} "
                    f"bytes={q17_total[1]}")
    if args.q17_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_partkey AS INTEGER) AS l_partkey, "
            f"CAST(l_quantity AS DECIMAL(15,2)) AS l_quantity, "
            f"CAST(l_extendedprice AS DECIMAL(15,2)) AS l_extendedprice "
            f"FROM lineitem) TO '{args.q17_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q17_lineitem_parquet: {args.q17_lineitem_parquet}"
    if args.q9_group_out:
        con.execute(Q9_GROUP_SQL)
        q9_rows, q9_total = export_columns(
            con, args.q9_group_out, Q9_GROUP_COLUMNS, "q9_group",
            cluster="g_q9_key", cluster_tiebreak=False)
        con.execute("DROP TABLE q9_group")
        message += (f" q9_group: {args.q9_group_out} rows={q9_rows} "
                    f"bytes={q9_total[1]}")
    if args.q9_lineitem_out:
        con.execute(Q9_LINEITEM_SQL)
        q9_rows, q9_total = export_columns(
            con, args.q9_lineitem_out, Q9_LINEITEM_COLUMNS, "q9_lineitem",
            cluster="l_q9_group_key, l_orderkey, l_linenumber",
            cluster_tiebreak=False)
        con.execute("DROP TABLE q9_lineitem")
        message += (f" q9_lineitem: {args.q9_lineitem_out} rows={q9_rows} "
                    f"bytes={q9_total[1]}")
    if args.q9_part_parquet:
        con.execute(
            f"COPY (SELECT CAST(p_partkey AS INTEGER) AS p_partkey, "
            f"CAST(p_name AS VARCHAR) AS p_name FROM part) TO "
            f"'{args.q9_part_parquet}' (FORMAT PARQUET)")
        message += f" q9_part_parquet: {args.q9_part_parquet}"
    if args.q9_supplier_parquet:
        con.execute(
            f"COPY (SELECT CAST(s_suppkey AS INTEGER) AS s_suppkey, "
            f"CAST(s_nationkey AS INTEGER) AS s_nationkey FROM supplier) TO "
            f"'{args.q9_supplier_parquet}' (FORMAT PARQUET)")
        message += f" q9_supplier_parquet: {args.q9_supplier_parquet}"
    if args.q9_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_partkey AS INTEGER) AS l_partkey, "
            f"CAST(l_suppkey AS INTEGER) AS l_suppkey, "
            f"CAST(l_orderkey AS INTEGER) AS l_orderkey, "
            f"CAST(l_extendedprice AS DECIMAL(15,2)) AS l_extendedprice, "
            f"CAST(l_discount AS DECIMAL(15,2)) AS l_discount, "
            f"CAST(l_quantity AS DECIMAL(15,2)) AS l_quantity "
            f"FROM lineitem) TO '{args.q9_lineitem_parquet}' "
            f"(FORMAT PARQUET)")
        message += f" q9_lineitem_parquet: {args.q9_lineitem_parquet}"
    if args.q9_partsupp_parquet:
        con.execute(
            f"COPY (SELECT CAST(ps_partkey AS INTEGER) AS ps_partkey, "
            f"CAST(ps_suppkey AS INTEGER) AS ps_suppkey, "
            f"CAST(ps_supplycost AS DECIMAL(15,2)) AS ps_supplycost "
            f"FROM partsupp) TO '{args.q9_partsupp_parquet}' "
            f"(FORMAT PARQUET)")
        message += f" q9_partsupp_parquet: {args.q9_partsupp_parquet}"
    if args.q9_orders_parquet:
        con.execute(
            f"COPY (SELECT CAST(o_orderkey AS INTEGER) AS o_orderkey, "
            f"CAST(o_orderdate AS DATE) AS o_orderdate FROM orders) TO "
            f"'{args.q9_orders_parquet}' (FORMAT PARQUET)")
        message += f" q9_orders_parquet: {args.q9_orders_parquet}"
    if args.q9_nation_parquet:
        con.execute(
            f"COPY (SELECT CAST(n_nationkey AS INTEGER) AS n_nationkey, "
            f"CAST(n_name AS VARCHAR) AS n_name FROM nation) TO "
            f"'{args.q9_nation_parquet}' (FORMAT PARQUET)")
        message += f" q9_nation_parquet: {args.q9_nation_parquet}"
    if args.q16_group_out:
        con.execute(Q16_GROUP_SQL)
        q16_rows, q16_total = export_columns(
            con, args.q16_group_out, Q16_GROUP_COLUMNS, "q16_group",
            cluster="g_q16_key", cluster_tiebreak=False)
        con.execute("DROP TABLE q16_group")
        message += (f" q16_group: {args.q16_group_out} rows={q16_rows} "
                    f"bytes={q16_total[1]}")
    if args.q16_probe_out:
        con.execute(Q16_PROBE_SQL)
        q16_rows, q16_total = export_columns(
            con, args.q16_probe_out, Q16_PROBE_COLUMNS, "q16_probe",
            cluster="p_q16_group_key, p_q16_suppkey", cluster_tiebreak=False)
        con.execute("DROP TABLE q16_probe")
        message += (f" q16_probe: {args.q16_probe_out} rows={q16_rows} "
                    f"bytes={q16_total[1]}")
    if args.q16_part_parquet:
        con.execute(
            f"COPY (SELECT CAST(p_partkey AS INTEGER) AS p_partkey, "
            f"CAST(p_brand AS VARCHAR) AS p_brand, "
            f"CAST(p_type AS VARCHAR) AS p_type, "
            f"CAST(p_size AS INTEGER) AS p_size FROM part) TO "
            f"'{args.q16_part_parquet}' (FORMAT PARQUET)")
        message += f" q16_part_parquet: {args.q16_part_parquet}"
    if args.q16_supplier_parquet:
        con.execute(
            f"COPY (SELECT CAST(s_suppkey AS INTEGER) AS s_suppkey, "
            f"CAST(s_comment AS VARCHAR) AS s_comment FROM supplier) TO "
            f"'{args.q16_supplier_parquet}' (FORMAT PARQUET)")
        message += f" q16_supplier_parquet: {args.q16_supplier_parquet}"
    if args.q16_partsupp_parquet:
        con.execute(
            f"COPY (SELECT CAST(ps_partkey AS INTEGER) AS ps_partkey, "
            f"CAST(ps_suppkey AS INTEGER) AS ps_suppkey FROM partsupp) TO "
            f"'{args.q16_partsupp_parquet}' (FORMAT PARQUET)")
        message += f" q16_partsupp_parquet: {args.q16_partsupp_parquet}"
    if args.q21_build_out:
        con.execute(Q21_BUILD_SQL)
        q21_rows, q21_total = export_columns(
            con, args.q21_build_out, Q21_BUILD_COLUMNS, "q21_build",
            cluster="g_q21_key", cluster_tiebreak=False)
        con.execute("DROP TABLE q21_build")
        message += (f" q21_build: {args.q21_build_out} rows={q21_rows} "
                    f"bytes={q21_total[1]}")
    if args.q21_probe_out:
        con.execute(Q21_PROBE_SQL)
        q21_rows, q21_total = export_columns(
            con, args.q21_probe_out, Q21_PROBE_COLUMNS, "q21_probe",
            cluster="p_q21_suppkey", cluster_tiebreak=False)
        con.execute("DROP TABLE q21_probe")
        message += (f" q21_probe: {args.q21_probe_out} rows={q21_rows} "
                    f"bytes={q21_total[1]}")
    if args.q21_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_orderkey AS INTEGER) AS l_orderkey, "
            f"CAST(l_suppkey AS INTEGER) AS l_suppkey, "
            f"CAST(l_commitdate AS DATE) AS l_commitdate, "
            f"CAST(l_receiptdate AS DATE) AS l_receiptdate FROM lineitem) TO "
            f"'{args.q21_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q21_lineitem_parquet: {args.q21_lineitem_parquet}"
    if args.q21_orders_parquet:
        con.execute(
            f"COPY (SELECT CAST(o_orderkey AS INTEGER) AS o_orderkey, "
            f"CAST(o_orderstatus AS VARCHAR) AS o_orderstatus FROM orders) TO "
            f"'{args.q21_orders_parquet}' (FORMAT PARQUET)")
        message += f" q21_orders_parquet: {args.q21_orders_parquet}"
    if args.q21_supplier_parquet:
        con.execute(
            f"COPY (SELECT CAST(s_suppkey AS INTEGER) AS s_suppkey, "
            f"CAST(s_name AS VARCHAR) AS s_name, "
            f"CAST(s_nationkey AS INTEGER) AS s_nationkey FROM supplier) TO "
            f"'{args.q21_supplier_parquet}' (FORMAT PARQUET)")
        message += f" q21_supplier_parquet: {args.q21_supplier_parquet}"
    if args.q21_nation_parquet:
        con.execute(
            f"COPY (SELECT CAST(n_nationkey AS INTEGER) AS n_nationkey, "
            f"CAST(n_name AS VARCHAR) AS n_name FROM nation) TO "
            f"'{args.q21_nation_parquet}' (FORMAT PARQUET)")
        message += f" q21_nation_parquet: {args.q21_nation_parquet}"
    if args.q20_build_out:
        con.execute(Q20_BUILD_SQL)
        q20_rows, q20_total = export_columns(
            con, args.q20_build_out, Q20_BUILD_COLUMNS, "q20_build",
            cluster="g_q20_key", cluster_tiebreak=False)
        con.execute("DROP TABLE q20_build")
        message += (f" q20_build: {args.q20_build_out} rows={q20_rows} "
                    f"bytes={q20_total[1]}")
    if args.q20_probe_out:
        con.execute(Q20_PROBE_SQL)
        q20_rows, q20_total = export_columns(
            con, args.q20_probe_out, Q20_PROBE_COLUMNS, "q20_probe",
            cluster="p_q20_suppkey", cluster_tiebreak=False)
        con.execute("DROP TABLE q20_probe")
        message += (f" q20_probe: {args.q20_probe_out} rows={q20_rows} "
                    f"bytes={q20_total[1]}")
    if args.q20_part_parquet:
        con.execute(
            f"COPY (SELECT CAST(p_partkey AS INTEGER) AS p_partkey, "
            f"CAST(p_name AS VARCHAR) AS p_name FROM part) TO "
            f"'{args.q20_part_parquet}' (FORMAT PARQUET)")
        message += f" q20_part_parquet: {args.q20_part_parquet}"
    if args.q20_supplier_parquet:
        con.execute(
            f"COPY (SELECT CAST(s_suppkey AS INTEGER) AS s_suppkey, "
            f"CAST(s_name AS VARCHAR) AS s_name, "
            f"CAST(s_address AS VARCHAR) AS s_address, "
            f"CAST(s_nationkey AS INTEGER) AS s_nationkey FROM supplier) TO "
            f"'{args.q20_supplier_parquet}' (FORMAT PARQUET)")
        message += f" q20_supplier_parquet: {args.q20_supplier_parquet}"
    if args.q20_nation_parquet:
        con.execute(
            f"COPY (SELECT CAST(n_nationkey AS INTEGER) AS n_nationkey, "
            f"CAST(n_name AS VARCHAR) AS n_name FROM nation) TO "
            f"'{args.q20_nation_parquet}' (FORMAT PARQUET)")
        message += f" q20_nation_parquet: {args.q20_nation_parquet}"
    if args.q20_partsupp_parquet:
        con.execute(
            f"COPY (SELECT CAST(ps_partkey AS INTEGER) AS ps_partkey, "
            f"CAST(ps_suppkey AS INTEGER) AS ps_suppkey, "
            f"CAST(ps_availqty AS INTEGER) AS ps_availqty FROM partsupp) TO "
            f"'{args.q20_partsupp_parquet}' (FORMAT PARQUET)")
        message += f" q20_partsupp_parquet: {args.q20_partsupp_parquet}"
    if args.q20_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_partkey AS INTEGER) AS l_partkey, "
            f"CAST(l_suppkey AS INTEGER) AS l_suppkey, "
            f"CAST(l_shipdate AS DATE) AS l_shipdate, "
            f"CAST(l_quantity AS DECIMAL(15,2)) AS l_quantity FROM lineitem) TO "
            f"'{args.q20_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q20_lineitem_parquet: {args.q20_lineitem_parquet}"
    if args.q2_build_out:
        con.execute(Q2_BUILD_SQL)
        q2_rows, q2_total = export_columns(
            con, args.q2_build_out, Q2_BUILD_COLUMNS, "q2_build",
            cluster="g_q2_key", cluster_tiebreak=False)
        con.execute("DROP TABLE q2_build")
        message += (f" q2_build: {args.q2_build_out} rows={q2_rows} "
                    f"bytes={q2_total[1]}")
    if args.q2_probe_out:
        con.execute(Q2_PROBE_SQL)
        q2_rows, q2_total = export_columns(
            con, args.q2_probe_out, Q2_PROBE_COLUMNS, "q2_probe",
            cluster="p_q2_key", cluster_tiebreak=False)
        con.execute("DROP TABLE q2_probe")
        message += (f" q2_probe: {args.q2_probe_out} rows={q2_rows} "
                    f"bytes={q2_total[1]}")
    if args.q2_part_parquet:
        con.execute(
            f"COPY (SELECT CAST(p_partkey AS INTEGER) AS p_partkey, "
            f"CAST(p_size AS INTEGER) AS p_size, "
            f"CAST(p_type AS VARCHAR) AS p_type, "
            f"CAST(p_mfgr AS VARCHAR) AS p_mfgr FROM part) TO "
            f"'{args.q2_part_parquet}' (FORMAT PARQUET)")
        message += f" q2_part_parquet: {args.q2_part_parquet}"
    if args.q2_supplier_parquet:
        con.execute(
            f"COPY (SELECT CAST(s_suppkey AS INTEGER) AS s_suppkey, "
            f"CAST(s_name AS VARCHAR) AS s_name, "
            f"CAST(s_address AS VARCHAR) AS s_address, "
            f"CAST(s_nationkey AS INTEGER) AS s_nationkey, "
            f"CAST(s_phone AS VARCHAR) AS s_phone, "
            f"CAST(s_acctbal AS DECIMAL(15,2)) AS s_acctbal, "
            f"CAST(s_comment AS VARCHAR) AS s_comment FROM supplier) TO "
            f"'{args.q2_supplier_parquet}' (FORMAT PARQUET)")
        message += f" q2_supplier_parquet: {args.q2_supplier_parquet}"
    if args.q2_nation_parquet:
        con.execute(
            f"COPY (SELECT CAST(n_nationkey AS INTEGER) AS n_nationkey, "
            f"CAST(n_name AS VARCHAR) AS n_name, "
            f"CAST(n_regionkey AS INTEGER) AS n_regionkey FROM nation) TO "
            f"'{args.q2_nation_parquet}' (FORMAT PARQUET)")
        message += f" q2_nation_parquet: {args.q2_nation_parquet}"
    if args.q2_region_parquet:
        con.execute(
            f"COPY (SELECT CAST(r_regionkey AS INTEGER) AS r_regionkey, "
            f"CAST(r_name AS VARCHAR) AS r_name FROM region) TO "
            f"'{args.q2_region_parquet}' (FORMAT PARQUET)")
        message += f" q2_region_parquet: {args.q2_region_parquet}"
    if args.q2_partsupp_parquet:
        con.execute(
            f"COPY (SELECT CAST(ps_partkey AS INTEGER) AS ps_partkey, "
            f"CAST(ps_suppkey AS INTEGER) AS ps_suppkey, "
            f"CAST(ps_supplycost AS DECIMAL(15,2)) AS ps_supplycost "
            f"FROM partsupp) TO "
            f"'{args.q2_partsupp_parquet}' (FORMAT PARQUET)")
        message += f" q2_partsupp_parquet: {args.q2_partsupp_parquet}"
    if args.q22_country_out:
        con.execute(
            "CREATE OR REPLACE TEMP TABLE q22_country AS "
            "SELECT * FROM (VALUES (13),(17),(18),(23),(29),(30),(31)) "
            "t(c_cntrycode)")
        q22_rows, q22_total = export_columns(
            con, args.q22_country_out, Q22_COUNTRY_COLUMNS, "q22_country",
            cluster="c_cntrycode", cluster_tiebreak=False)
        con.execute("DROP TABLE q22_country")
        message += (f" q22_country: {args.q22_country_out} rows={q22_rows} "
                    f"bytes={q22_total[1]}")
    if args.q22_customer_out:
        con.execute(Q22_CUSTOMER_SQL)
        q22_rows, q22_total = export_columns(
            con, args.q22_customer_out, Q22_CUSTOMER_COLUMNS, "q22_customer",
            cluster="c_cntrycode, c_custkey", cluster_tiebreak=False)
        con.execute("DROP TABLE q22_customer")
        message += (f" q22_customer: {args.q22_customer_out} rows={q22_rows} "
                    f"bytes={q22_total[1]}")
    if args.q22_customer_parquet:
        con.execute(
            f"COPY (SELECT CAST(c_custkey AS INTEGER) AS c_custkey, "
            f"CAST(c_phone AS VARCHAR) AS c_phone, "
            f"CAST(c_acctbal AS DECIMAL(15,2)) AS c_acctbal FROM customer) TO "
            f"'{args.q22_customer_parquet}' (FORMAT PARQUET)")
        message += f" q22_customer_parquet: {args.q22_customer_parquet}"
    if args.q22_orders_parquet:
        con.execute(
            f"COPY (SELECT CAST(o_custkey AS INTEGER) AS o_custkey, "
            f"CAST(o_orderdate AS DATE) AS o_orderdate FROM orders) TO "
            f"'{args.q22_orders_parquet}' (FORMAT PARQUET)")
        message += f" q22_orders_parquet: {args.q22_orders_parquet}"
    if args.q13_customer_out:
        q13_rows, q13_total = export_columns(
            con, args.q13_customer_out, Q13_CUSTOMER_COLUMNS, "customer",
            cluster="c_custkey", cluster_tiebreak=False)
        message += (f" q13_customer: {args.q13_customer_out} rows={q13_rows} "
                    f"bytes={q13_total[1]}")
    if args.q13_orders_out:
        q13_rows, q13_total = export_columns(
            con, args.q13_orders_out, Q13_ORDERS_COLUMNS, "orders",
            cluster="o_custkey, o_orderkey", cluster_tiebreak=False)
        message += (f" q13_orders: {args.q13_orders_out} rows={q13_rows} "
                    f"bytes={q13_total[1]}")
    if args.q13_orders_parquet:
        con.execute(
            f"COPY (SELECT CAST(o_orderkey AS INTEGER) AS o_orderkey, "
            f"CAST(o_custkey AS INTEGER) AS o_custkey, "
            f"CAST(o_comment AS VARCHAR) AS o_comment FROM orders) TO "
            f"'{args.q13_orders_parquet}' (FORMAT PARQUET)")
        message += f" q13_orders_parquet: {args.q13_orders_parquet}"
    if args.q7_orders_out:
        q7_table = (
            "(SELECT o.o_orderkey AS o_orderkey, "
            "CAST(CASE WHEN n.n_name = 'FRANCE' THEN 1 "
            "WHEN n.n_name = 'GERMANY' THEN 2 ELSE 0 END AS INTEGER) "
            "AS o_cust_side "
            "FROM orders o JOIN customer c ON o.o_custkey = c.c_custkey "
            "JOIN nation n ON c.c_nationkey = n.n_nationkey) AS q7_orders"
        )
        q7_rows, q7_total = export_columns(
            con, args.q7_orders_out, Q7_ORDERS_COLUMNS, q7_table,
            cluster="o_orderkey", cluster_tiebreak=False)
        message += (f" q7_orders: {args.q7_orders_out} rows={q7_rows} "
                    f"bytes={q7_total[1]}")
    if args.q7_lineitem_out:
        q7_table = (
            "(SELECT l.l_orderkey AS l_orderkey, "
            "l.l_linenumber AS l_linenumber, "
            "CAST(l.l_shipdate - DATE '1970-01-01' AS INTEGER) AS l_shipdate, "
            "CAST(CASE WHEN n.n_name IN ('FRANCE','GERMANY') THEN 1 ELSE 0 END "
            "AS INTEGER) AS l_supp_in_scope, "
            "CAST(CASE WHEN n.n_name = 'FRANCE' AND EXTRACT(YEAR FROM l.l_shipdate) = 1995 "
            "THEN ROUND(l.l_extendedprice * 100) * (100 - ROUND(l.l_discount * 100)) ELSE 0.0 END AS DOUBLE) "
            "AS l_rev_fr_1995, "
            "CAST(CASE WHEN n.n_name = 'FRANCE' AND EXTRACT(YEAR FROM l.l_shipdate) = 1996 "
            "THEN ROUND(l.l_extendedprice * 100) * (100 - ROUND(l.l_discount * 100)) ELSE 0.0 END AS DOUBLE) "
            "AS l_rev_fr_1996, "
            "CAST(CASE WHEN n.n_name = 'GERMANY' AND EXTRACT(YEAR FROM l.l_shipdate) = 1995 "
            "THEN ROUND(l.l_extendedprice * 100) * (100 - ROUND(l.l_discount * 100)) ELSE 0.0 END AS DOUBLE) "
            "AS l_rev_de_1995, "
            "CAST(CASE WHEN n.n_name = 'GERMANY' AND EXTRACT(YEAR FROM l.l_shipdate) = 1996 "
            "THEN ROUND(l.l_extendedprice * 100) * (100 - ROUND(l.l_discount * 100)) ELSE 0.0 END AS DOUBLE) "
            "AS l_rev_de_1996 "
            "FROM lineitem l JOIN supplier s ON l.l_suppkey = s.s_suppkey "
            "JOIN nation n ON s.s_nationkey = n.n_nationkey) AS q7_li"
        )
        q7_rows, q7_total = export_columns(
            con, args.q7_lineitem_out, Q7_LINEITEM_COLUMNS, q7_table,
            cluster="l_orderkey, l_linenumber", cluster_tiebreak=False)
        message += (f" q7_lineitem: {args.q7_lineitem_out} rows={q7_rows} "
                    f"bytes={q7_total[1]}")
    if args.q7_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_orderkey AS INTEGER) AS l_orderkey, "
            f"CAST(l_suppkey AS INTEGER) AS l_suppkey, "
            f"CAST(l_shipdate - DATE '1970-01-01' AS INTEGER) AS l_shipdate, "
            f"CAST(l_extendedprice AS DOUBLE) AS l_extendedprice, "
            f"CAST(l_discount AS DOUBLE) AS l_discount FROM lineitem) TO "
            f"'{args.q7_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q7_lineitem_parquet: {args.q7_lineitem_parquet}"
    if args.q8_orders_out:
        q8_table = (
            "(SELECT o.o_orderkey AS o_orderkey, "
            "CAST(o.o_orderdate - DATE '1970-01-01' AS INTEGER) AS o_orderdate, "
            "CAST(EXTRACT(YEAR FROM o.o_orderdate) AS INTEGER) AS o_year, "
            "CAST(CASE WHEN r.r_name = 'AMERICA' THEN 1 ELSE 0 END AS INTEGER) "
            "AS o_america_flag "
            "FROM orders o JOIN customer c ON o.o_custkey = c.c_custkey "
            "JOIN nation n ON c.c_nationkey = n.n_nationkey "
            "JOIN region r ON n.n_regionkey = r.r_regionkey) AS q8_orders"
        )
        q8_rows, q8_total = export_columns(
            con, args.q8_orders_out, Q8_ORDERS_COLUMNS, q8_table,
            cluster="o_orderkey", cluster_tiebreak=False)
        message += (f" q8_orders: {args.q8_orders_out} rows={q8_rows} "
                    f"bytes={q8_total[1]}")
    if args.q8_lineitem_out:
        q8_table = (
            "(SELECT l.l_orderkey AS l_orderkey, "
            "CAST(CASE WHEN p.p_type = 'ECONOMY ANODIZED STEEL' THEN 1 ELSE 0 END "
            "AS INTEGER) AS l_part_type_flag, "
            "CAST(CASE WHEN n2.n_name = 'BRAZIL' THEN 1.0 ELSE 0.0 END AS DOUBLE) "
            "AS l_brazil_indicator, "
            "CAST(ROUND(l.l_extendedprice * 100) AS DOUBLE) AS l_extendedprice, "
            "CAST(ROUND(l.l_discount * 100) AS DOUBLE) AS l_discount "
            "FROM lineitem l JOIN part p ON l.l_partkey = p.p_partkey "
            "JOIN supplier s ON l.l_suppkey = s.s_suppkey "
            "JOIN nation n2 ON s.s_nationkey = n2.n_nationkey) AS q8_li"
        )
        q8_rows, q8_total = export_columns(
            con, args.q8_lineitem_out, Q8_LINEITEM_COLUMNS, q8_table,
            cluster="l_orderkey", cluster_tiebreak=False)
        message += (f" q8_lineitem: {args.q8_lineitem_out} rows={q8_rows} "
                    f"bytes={q8_total[1]}")
    if args.q8_lineitem_parquet:
        con.execute(
            f"COPY (SELECT CAST(l_orderkey AS INTEGER) AS l_orderkey, "
            f"CAST(l_partkey AS INTEGER) AS l_partkey, "
            f"CAST(l_suppkey AS INTEGER) AS l_suppkey, "
            f"CAST(l_extendedprice AS DOUBLE) AS l_extendedprice, "
            f"CAST(l_discount AS DOUBLE) AS l_discount FROM lineitem) TO "
            f"'{args.q8_lineitem_parquet}' (FORMAT PARQUET)")
        message += f" q8_lineitem_parquet: {args.q8_lineitem_parquet}"
    if args.q8_part_parquet:
        con.execute(
            f"COPY (SELECT CAST(p_partkey AS INTEGER) AS p_partkey, "
            f"CAST(p_type AS VARCHAR) AS p_type FROM part) TO "
            f"'{args.q8_part_parquet}' (FORMAT PARQUET)")
        message += f" q8_part_parquet: {args.q8_part_parquet}"
    if args.q8_supplier_parquet:
        con.execute(
            f"COPY (SELECT CAST(s_suppkey AS INTEGER) AS s_suppkey, "
            f"CAST(s_nationkey AS INTEGER) AS s_nationkey FROM supplier) TO "
            f"'{args.q8_supplier_parquet}' (FORMAT PARQUET)")
        message += f" q8_supplier_parquet: {args.q8_supplier_parquet}"
    if args.q8_nation_parquet:
        con.execute(
            f"COPY (SELECT CAST(n_nationkey AS INTEGER) AS n_nationkey, "
            f"CAST(n_name AS VARCHAR) AS n_name, "
            f"CAST(n_regionkey AS INTEGER) AS n_regionkey FROM nation) TO "
            f"'{args.q8_nation_parquet}' (FORMAT PARQUET)")
        message += f" q8_nation_parquet: {args.q8_nation_parquet}"
    if args.q8_region_parquet:
        con.execute(
            f"COPY (SELECT CAST(r_regionkey AS INTEGER) AS r_regionkey, "
            f"CAST(r_name AS VARCHAR) AS r_name FROM region) TO "
            f"'{args.q8_region_parquet}' (FORMAT PARQUET)")
        message += f" q8_region_parquet: {args.q8_region_parquet}"
    if args.parquet:
        export_parquet(con, args.parquet)
        message += f" parquet: {args.parquet}"
    print(message.strip())
    return 0


if __name__ == "__main__":
    sys.exit(main())
