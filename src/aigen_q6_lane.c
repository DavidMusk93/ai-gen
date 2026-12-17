#include "aigen_q6_lane.h"
#include "aigen_q6_codegen.h"
#include "jitkit_ir.h"
#include <stdio.h>
#include <string.h>

int aigen_q6_release(aigen_q6_lane *lane, char *err, size_t cap) {
  if (!lane->engine) return 1;
  jitkit_ledger final = {0};
  jitkit_status status = jitkit_destroy(lane->engine, &final, err, cap);
  lane->engine = NULL;
  return status == JITKIT_OK && !final.mapping_live && !final.mapping_bytes;
}

int aigen_q6_prepare(aigen_q6_lane *lane, const aigen_q6_plan *p, int staged,
                    int native, char *err, size_t cap) {
  memset(lane, 0, sizeof *lane);
  jitkit_config config = {0};
  config.opt_level = 3; config.max_object_bytes = 4u << 20;
  jitkit_target_info host;
  if (native) {
    if (jitkit_target_host(&host, err, cap) != JITKIT_OK) return 0;
    config.triple = host.triple; config.cpu = host.cpu; config.features = host.features;
  }
  if (jitkit_create(&config, &lane->engine, err, cap) != JITKIT_OK) return 0;
  /* The optimizer may lower decode to libc intrinsics; publish only these. */
  if (jitkit_add_host_symbol(lane->engine, "memcpy", (void *)&memcpy, err, cap) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "memset", (void *)&memset, err, cap) != JITKIT_OK)
    goto fail;
  LLVMContextRef context = LLVMContextCreate();
  const char *problem = NULL;
  LLVMModuleRef module = aigen_q6_codegen(p, staged, context, &problem);
  if (!module) { snprintf(err, cap, "%s", problem); LLVMContextDispose(context); goto fail; }
  jitkit_status status = jitkit_add_module(lane->engine, module, err, cap);
  LLVMDisposeModule(module); LLVMContextDispose(context);
  if (status != JITKIT_OK) goto fail;
  void *entry = NULL;
  if (staged) {
    if (jitkit_lookup(lane->engine, "q6_decode", &entry, err, cap) != JITKIT_OK) goto fail;
    lane->decode = (aigen_q6_fn)entry;
  }
  if (jitkit_lookup(lane->engine, "q6_aggregate", &entry, err, cap) != JITKIT_OK) goto fail;
  lane->aggregate = (aigen_q6_fn)entry;
  jitkit_target_read(lane->engine, &lane->target);
  jitkit_ledger_read(lane->engine, &lane->ledger);
  return 1;
fail:
  { char teardown[256]; (void)aigen_q6_release(lane, teardown, sizeof teardown); }
  return 0;
}
