#include "aigen_parquet_lane.h"
#include "aigen_parquet_codegen.h"
#include "jitkit_ir.h"
#include <string.h>

int aigen_parquet_lane_release(aigen_parquet_lane *lane, char *error,
                               size_t cap) {
  if (!lane->engine)
    return 1;
  jitkit_ledger final = {0};
  jitkit_status status = jitkit_destroy(lane->engine, &final, error, cap);
  lane->engine = NULL;
  lane->scan = NULL;
  return status == JITKIT_OK && !final.mapping_live && !final.mapping_bytes;
}

int aigen_parquet_lane_prepare(aigen_parquet_lane *lane, int native,
                               char *error, size_t cap) {
  memset(lane, 0, sizeof *lane);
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
  LLVMContextRef context = LLVMContextCreate();
  LLVMModuleRef module = aigen_parquet_codegen(context, error, cap);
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
  lane->scan = (aigen_parquet_q6_fn)entry;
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
