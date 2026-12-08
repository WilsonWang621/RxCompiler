# Commands for the C++ compiler. See README-EN.md or README-ZH.md.
COMPILER ?= ./target/compiler
BUILD_COMPILER ?= ./scripts/build.sh
CLANG ?= clang-22

# Execution stages link the C runtime. Semantic-only tests need just the compiler.
RUNTIME_BUILD = if command -v "$(CLANG)" >/dev/null 2>&1; then \
    $(CLANG) --target=riscv32-unknown-none-elf -march=rv32im -mabi=ilp32 \
        -O2 -fno-builtin -mllvm -riscv-no-aliases -S src/runtime/runtime.c -o {runtime}; \
    else cp src/runtime/runtime.s {runtime}; fi
BUILD = $(BUILD_COMPILER) $(if $(filter semantic,$(strip $(STAGE))),,&& $(RUNTIME_BUILD))

# Parse, resolve names and check types without generating IR.
SEMANTIC = $(COMPILER) --stage semantic {source}

# Emit LLVM IR; the test runner lowers it with Clang and executes it in REIMU.
IR = $(COMPILER) --stage ir {source} -o {output}

# Emit RV32IM/ILP32 assembly. CI also validates it with the Clang assembler.
CODEGEN_CHECK_ASSEMBLY ?= false
CODEGEN = $(COMPILER) --stage codegen {source} -o {output} \
    $(if $(filter true,$(CODEGEN_CHECK_ASSEMBLY)),&& "$(CLANG)" --target=riscv32-unknown-none-elf -march=rv32im -mabi=ilp32 -c {output} -o /dev/null)

# Build REIMU separately before running IR/codegen/optimization tests.
RUN = xmake run -P vendor/REIMU reimu --memory=256M --stack=1M \
    -f {output},{runtime} -o {stdout} -p {profile} 1>&2
