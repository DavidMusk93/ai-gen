#include "aigen_parquet_lane.h"
#include "aigen_parquet_codegen.h"
#include "jitkit_ir.h"
#include <stdio.h>
#include <string.h>

int aigen_parquet_lane_release(aigen_parquet_lane *lane, char *error,
                               size_t cap) {
  if (!lane->engine)
    return 1;
  jitkit_ledger final = {0};
  jitkit_status status = jitkit_destroy(lane->engine, &final, error, cap);
  lane->engine = NULL;
  lane->scan = NULL;
  lane->scan_features = NULL;
  memset(&lane->decode, 0, sizeof lane->decode);
  memset(&lane->decode_map, 0, sizeof lane->decode_map);
  return status == JITKIT_OK && !final.mapping_live && !final.mapping_bytes;
}

int aigen_parquet_lane_prepare(aigen_parquet_lane *lane,
                               const aigen_parquet_prepared *prep, int native,
                               char *error, size_t cap) {
  memset(lane, 0, sizeof *lane);
  uint32_t index_bytes[3] = {4, 4, 4};
  uint64_t width_masks[3] = {0, 0, 0};
  aigen_parquet_prepared_decode_info(prep, index_bytes, width_masks);
  jitkit_config config = {0};
  config.opt_level = 3;
  config.max_object_bytes = 4u << 20;
  jitkit_target_info host;
  if (native) {
    if (jitkit_target_host(&host, error, cap) != JITKIT_OK)
      return 0;
    config.triple = host.triple;
    config.cpu = host.cpu;
    config.features = host.features;
  }
  if (jitkit_create(&config, &lane->engine, error, cap) != JITKIT_OK)
    return 0;
  if (jitkit_add_host_symbol(lane->engine, "memcpy", (void *)&memcpy, error,
                             cap) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "memset", (void *)&memset, error,
                             cap) != JITKIT_OK)
    goto fail;
  LLVMContextRef context = LLVMContextCreate();
  LLVMModuleRef module =
      aigen_parquet_codegen(context, index_bytes, width_masks, error, cap);
  if (!module) {
    LLVMContextDispose(context);
    goto fail;
  }
  jitkit_status status = jitkit_add_module(lane->engine, module, error, cap);
  LLVMDisposeModule(module);
  LLVMContextDispose(context);
  if (status != JITKIT_OK)
    goto fail;
  void *entry = NULL;
  if (jitkit_lookup(lane->engine, "parquet_q6_scan", &entry, error, cap) !=
      JITKIT_OK)
    goto fail;
  lane->scan = (aigen_parquet_q6_narrow_fn)entry;
  if (jitkit_lookup(lane->engine, "parquet_q6_scan_features", &entry, error,
                    cap) != JITKIT_OK)
    goto fail;
  lane->scan_features = (aigen_parquet_q6_feature_fn)entry;
  for (unsigned column = 0; column < 3; ++column)
    for (unsigned width = 1; width <= 16; ++width) {
      if (!(width_masks[column] & (UINT64_C(1) << width)))
        continue;
      char name[64];
      snprintf(name, sizeof name, "parquet_decode_c%u_w%u", column, width);
      void *decode = NULL;
      if (jitkit_lookup(lane->engine, name, &decode, error, cap) !=
          JITKIT_OK)
        goto fail;
      lane->decode.column[column][width] = (aigen_parquet_decode_fn)decode;
      snprintf(name, sizeof name, "parquet_decode_c%u_w%u_map", column, width);
      if (jitkit_lookup(lane->engine, name, &decode, error, cap) != JITKIT_OK)
        goto fail;
      lane->decode_map.column[column][width] =
          (aigen_parquet_decode_map_fn)decode;
    }
  jitkit_target_read(lane->engine, &lane->target);
  jitkit_ledger_read(lane->engine, &lane->ledger);
  return 1;
fail: {
  char ignored[256];
  jitkit_ledger final = {0};
  if (lane->engine)
    (void)jitkit_destroy(lane->engine, &final, ignored, sizeof ignored);
  memset(lane, 0, sizeof *lane);
  return 0;
}
}
