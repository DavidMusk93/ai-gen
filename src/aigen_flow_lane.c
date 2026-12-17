#include "aigen_flow_lane.h"
#include "aigen_flow_codegen.h"
#include "jitkit_ir.h"
#include <string.h>

int aigen_flow_release(aigen_flow_lane *lane, char *error, size_t cap) {
  if (!lane->engine)
    return 1;
  jitkit_ledger final = {0};
  jitkit_status status = jitkit_destroy(lane->engine, &final, error, cap);
  lane->engine = NULL;
  lane->aggregate = NULL;
  lane->finalize = NULL;
  return status == JITKIT_OK && !final.mapping_live && !final.mapping_bytes;
}
int aigen_flow_prepare(aigen_flow_lane *lane, const aigen_flow_plan *p,
                       const aigen_flow_data *d, aigen_flow_strategy strategy,
                       int native, char *error, size_t cap) {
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
  if (jitkit_add_host_symbol(lane->engine, "memcpy", (void *)&memcpy, error,
                             cap) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "memset", (void *)&memset, error,
                             cap) != JITKIT_OK)
    goto fail;
  LLVMContextRef context = LLVMContextCreate();
  LLVMModuleRef module =
      aigen_flow_codegen(p, d, strategy, context, error, cap);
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
  if (jitkit_lookup(lane->engine, "flow_aggregate", &entry, error, cap) !=
      JITKIT_OK)
    goto fail;
  lane->aggregate = (aigen_flow_fn)entry;
  if (jitkit_lookup(lane->engine, "flow_finalize", &entry, error, cap) !=
      JITKIT_OK)
    goto fail;
  lane->finalize = (aigen_flow_fn)entry;
  jitkit_target_read(lane->engine, &lane->target);
  jitkit_ledger_read(lane->engine, &lane->ledger);
  return 1;
fail: {
  char teardown[256];
  (void)aigen_flow_release(lane, teardown, sizeof teardown);
}
  return 0;
}
