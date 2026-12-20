#include "aigen_parquet_write_lane.h"
#include "aigen_parquet_write_codegen.h"
#include "jitkit_ir.h"
#include <stdio.h>
#include <string.h>

int aigen_parquet_write_lane_release(aigen_parquet_write_lane *lane,
                                     char *error, size_t cap) {
  if (!lane->engine)
    return 1;
  jitkit_ledger final = {0};
  jitkit_status status = jitkit_destroy(lane->engine, &final, error, cap);
  lane->engine = NULL;
  memset(&lane->encoders, 0, sizeof lane->encoders);
  return status == JITKIT_OK && !final.mapping_live && !final.mapping_bytes;
}

int aigen_parquet_write_lane_prepare(aigen_parquet_write_lane *lane, int native,
                                     char *error, size_t cap) {
  memset(lane, 0, sizeof *lane);
  jitkit_config config = {0};
  config.opt_level = 3;
  config.max_object_bytes = 8u << 20;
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
  LLVMModuleRef module = aigen_parquet_write_codegen(context, error, cap);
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
  if (jitkit_lookup(lane->engine, "parquet_plain_d1", &entry, error, cap) !=
      JITKIT_OK)
    goto fail;
  lane->encoders.plain_d1 = (aigen_parquet_plain_fn)entry;
  if (jitkit_lookup(lane->engine, "parquet_plain_d100", &entry, error, cap) !=
      JITKIT_OK)
    goto fail;
  lane->encoders.plain_d100 = (aigen_parquet_plain_fn)entry;
  if (jitkit_lookup(lane->engine, "parquet_plain_u8_d1", &entry, error, cap) !=
      JITKIT_OK)
    goto fail;
  lane->encoders.plain_u8_d1 = (aigen_parquet_plain_u8_fn)entry;
  if (jitkit_lookup(lane->engine, "parquet_plain_u8_d100", &entry, error,
                    cap) != JITKIT_OK)
    goto fail;
  lane->encoders.plain_u8_d100 = (aigen_parquet_plain_u8_fn)entry;
  if (jitkit_lookup(lane->engine, "parquet_plain_u16_i32", &entry, error,
                    cap) != JITKIT_OK)
    goto fail;
  lane->encoders.plain_u16_i32 = (aigen_parquet_plain_u16_fn)entry;
  for (unsigned width = 1; width <= 32; ++width) {
    char name[48];
    snprintf(name, sizeof name, "parquet_pack_w%u", width);
    entry = NULL;
    if (jitkit_lookup(lane->engine, name, &entry, error, cap) != JITKIT_OK)
      goto fail;
    lane->encoders.pack[width] = (aigen_parquet_pack_fn)entry;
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
