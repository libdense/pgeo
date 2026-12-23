CC      ?= gcc
CLANG   ?= clang
NVCC    ?= nvcc
CCBIN   ?= clang-14
LEAN    ?= lean
NODE    ?= node
FLOCK   ?= flock
GPU_LOCK := /dev/shm/colony_rtx3070_gpu.lock

CFLAGS_COMMON := -std=c11 -Iinclude -ffp-contract=off -Wall -Wextra -Werror
CFLAGS_O3     := $(CFLAGS_COMMON) -O3
CFLAGS_O0     := $(CFLAGS_COMMON) -O0
CFLAGS_ASAN   := $(CFLAGS_COMMON) -O1 -g -fsanitize=address,undefined -static-libasan -fno-omit-frame-pointer

WASM_FLAGS := --target=wasm32 -O3 -msimd128 -mbulk-memory -fno-builtin -nostdlib \
              -ffp-contract=off -Wall -Wextra -Werror -Iinclude \
              -Wl,--no-entry -Wl,--export-dynamic -Wl,--gc-sections -Wl,--strip-all

NVCC_FLAGS := -ccbin $(CCBIN) -O3 --fmad=false -Iinclude \
              -Xptxas=-v,--warn-on-local-memory-usage,--warn-on-spills

.PHONY: all cpu wasm cuda sm75 lean test adversarial bench clean

all: cpu wasm

cpu: bin/pgeo bin/pgeo_o0 bin/pgeo_clang bin/pgeo_asan

bin:
	mkdir -p bin

wasm: wasm/pgeo.wasm

bin/pgeo: src/pgeo_core.c include/pgeo_abi.h | bin
	$(CC) $(CFLAGS_O3) -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

bin/pgeo_o0: src/pgeo_core.c include/pgeo_abi.h | bin
	$(CC) $(CFLAGS_O0) -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

bin/pgeo_clang: src/pgeo_core.c include/pgeo_abi.h | bin
	$(CLANG) $(CFLAGS_O3) -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

bin/pgeo_asan: src/pgeo_core.c include/pgeo_abi.h | bin
	$(CC) $(CFLAGS_ASAN) -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

wasm/pgeo.wasm: src/pgeo_core.c include/pgeo_abi.h
	mkdir -p wasm
	$(CLANG) $(WASM_FLAGS) src/pgeo_core.c -o $@

bin/test_pgeo_adversarial: tests/test_pgeo_adversarial.c src/pgeo_core.c include/pgeo_abi.h | bin
	$(CC) $(CFLAGS_O3) tests/test_pgeo_adversarial.c src/pgeo_core.c -o $@

bin/test_pgeo_adversarial_asan: tests/test_pgeo_adversarial.c src/pgeo_core.c include/pgeo_abi.h | bin
	$(CC) $(CFLAGS_ASAN) tests/test_pgeo_adversarial.c src/pgeo_core.c -o $@

cuda: bin/pgeo_gpu_sm86 sm75

bin/pgeo_gpu_sm86: cuda/pgeo_gpu_sm86.cu include/pgeo_abi.h | bin
	$(NVCC) -arch=sm_86 $(NVCC_FLAGS) cuda/pgeo_gpu_sm86.cu -o $@

sm75: cuda/pgeo_gpu_sm86.cu include/pgeo_abi.h | bin
	$(NVCC) -arch=sm_75 -cubin $(NVCC_FLAGS) cuda/pgeo_gpu_sm86.cu -o bin/pgeo_gpu_sm75.cubin

lean:
	$(LEAN) -DwarningAsError=true lean/PgeoProofs.lean

test: cpu wasm
	./bin/pgeo_o0 verify
	./bin/pgeo verify
	./bin/pgeo_clang verify
	./bin/pgeo_asan verify
	$(NODE) bin/pgeo.mjs verify

adversarial: bin/test_pgeo_adversarial bin/test_pgeo_adversarial_asan
	./bin/test_pgeo_adversarial
	./bin/test_pgeo_adversarial_asan

bench: cpu cuda
	./bin/pgeo bench-fast
	timeout 30 $(FLOCK) $(GPU_LOCK) ./bin/pgeo_gpu_sm86

clean:
	rm -f bin/pgeo bin/pgeo_o0 bin/pgeo_clang bin/pgeo_asan \
	      bin/test_pgeo_adversarial bin/test_pgeo_adversarial_asan \
	      bin/pgeo_gpu_sm86 bin/pgeo_gpu_sm75.cubin wasm/pgeo.wasm
