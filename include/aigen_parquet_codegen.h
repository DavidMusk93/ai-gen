#ifndef AIGEN_PARQUET_CODEGEN_H
#define AIGEN_PARQUET_CODEGEN_H

#include "aigen_parquet.h"
#include <llvm-c/Core.h>

LLVMModuleRef aigen_parquet_codegen(LLVMContextRef context,
                                    const uint32_t index_bytes[3],
                                    const uint64_t width_masks[3],
                                    char *error, size_t cap);

#endif
