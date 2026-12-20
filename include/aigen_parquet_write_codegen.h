#ifndef AIGEN_PARQUET_WRITE_CODEGEN_H
#define AIGEN_PARQUET_WRITE_CODEGEN_H

#include <llvm-c/Core.h>
#include <stddef.h>

LLVMModuleRef aigen_parquet_write_codegen(LLVMContextRef context, char *error,
                                          size_t cap);

#endif
