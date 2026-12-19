#ifndef AIGEN_PARQUET_CODEGEN_H
#define AIGEN_PARQUET_CODEGEN_H

#include "aigen_parquet.h"
#include <llvm-c/Core.h>

LLVMModuleRef aigen_parquet_codegen(LLVMContextRef context, char *error,
                                    size_t cap);

#endif
