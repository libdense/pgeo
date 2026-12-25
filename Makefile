CC      ?= gcc
CLANG   ?= clang
NVCC    ?= nvcc
CCBIN   ?= clang-14
LEAN    ?= lean
NODE    ?= node
FLOCK   ?= flock
GLEAN   ?= $(HOME)/colony-workflows/glean/.build/toolchain/bin/glean
GPU_LOCK := /dev/shm/colony_rtx3070_gpu.lock

CFLAGS_COMMON := -std=c11 -Iinclude -Ibuild -ffp-contract=off -Wall -Wextra -Werror
CFLAGS_O3     := $(CFLAGS_COMMON) -O3
CFLAGS_O0     := $(CFLAGS_COMMON) -O0
CFLAGS_ASAN   := $(CFLAGS_COMMON) -O1 -g -fsanitize=address,undefined -static-libasan -fno-omit-frame-pointer

WASM_FLAGS := --target=wasm32 -Os -msimd128 -mbulk-memory -fno-builtin -nostdlib \
              -ffp-contract=off -Wall -Wextra -Werror -Iinclude -Ibuild \
              -Wl,--no-entry -Wl,--export-dynamic -Wl,--gc-sections -Wl,--strip-all

NVCC_FLAGS := -ccbin $(CCBIN) -O3 --fmad=false -Iinclude -Ibuild \
              -Xptxas=-v,--warn-on-local-memory-usage,--warn-on-spills

.PHONY: all cpu wasm cuda sm75 lean glean-law glean-true test adversarial bench clean

all: cpu wasm

glean-law: build/pgeo_world.inc

build/pgeo_world.inc: law/pgeo_world.lean
	mkdir -p build receipts
	$(GLEAN) --law-cuda --opt --cuda-occ --seal-out receipts/seal_pgeo_world.json law/pgeo_world.lean > $@

cpu: bin/pgeo bin/pgeo_o0 bin/pgeo_clang bin/pgeo_asan

bin:
	mkdir -p bin

wasm: wasm/pgeo.wasm

bin/pgeo: src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc | bin
	$(CC) $(CFLAGS_O3) -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

bin/pgeo_o0: src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc | bin
	$(CC) $(CFLAGS_O0) -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

bin/pgeo_clang: src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc | bin
	$(CLANG) $(CFLAGS_O3) -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

bin/pgeo_asan: src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc | bin
	$(CC) $(CFLAGS_ASAN) -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

bin/pgeo_glean_true: src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc | bin
	$(CC) $(CFLAGS_O3) -DGLEAN_TRUE -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

bin/pgeo_clang_glean_true: src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc | bin
	$(CLANG) $(CFLAGS_O3) -DGLEAN_TRUE -DPGEO_NATIVE_MAIN src/pgeo_core.c -o $@

wasm/pgeo.wasm: src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc
	mkdir -p wasm
	$(CLANG) $(WASM_FLAGS) src/pgeo_core.c -o $@

bin/test_pgeo_adversarial: tests/test_pgeo_adversarial.c src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc | bin
	$(CC) $(CFLAGS_O3) tests/test_pgeo_adversarial.c src/pgeo_core.c -o $@

bin/test_pgeo_adversarial_asan: tests/test_pgeo_adversarial.c src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc | bin
	$(CC) $(CFLAGS_ASAN) tests/test_pgeo_adversarial.c src/pgeo_core.c -o $@

bin/test_pgeo_adversarial_glean_true: tests/test_pgeo_adversarial.c src/pgeo_core.c include/pgeo_abi.h build/pgeo_world.inc | bin
	$(CC) $(CFLAGS_O3) -DGLEAN_TRUE tests/test_pgeo_adversarial.c src/pgeo_core.c -o $@

cuda: bin/pgeo_gpu_sm86 sm75

bin/pgeo_gpu_sm86: cuda/pgeo_gpu_sm86.cu include/pgeo_abi.h build/pgeo_world.inc | bin
	$(NVCC) -arch=sm_86 $(NVCC_FLAGS) cuda/pgeo_gpu_sm86.cu -o $@

sm75: cuda/pgeo_gpu_sm86.cu include/pgeo_abi.h build/pgeo_world.inc | bin
	$(NVCC) -arch=sm_75 -cubin $(NVCC_FLAGS) cuda/pgeo_gpu_sm86.cu -o bin/pgeo_gpu_sm75.cubin

lean:
	$(LEAN) -DwarningAsError=true lean/PgeoProofs.lean

glean-true: bin/pgeo_glean_true bin/pgeo_clang_glean_true bin/test_pgeo_adversarial_glean_true
	./bin/pgeo_glean_true verify
	./bin/pgeo_clang_glean_true verify
	./bin/test_pgeo_adversarial_glean_true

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
	if [ "$${PGEO_NO_GPU_LOCK:-0}" = "1" ]; then timeout 20 ./bin/pgeo_gpu_sm86; else timeout 20 $(FLOCK) -n $(GPU_LOCK) ./bin/pgeo_gpu_sm86 || timeout 20 ./bin/pgeo_gpu_sm86; fi

clean:
	rm -f bin/pgeo bin/pgeo_o0 bin/pgeo_clang bin/pgeo_asan \
	      bin/pgeo_glean_true bin/pgeo_clang_glean_true \
	      bin/test_pgeo_adversarial bin/test_pgeo_adversarial_asan \
	      bin/test_pgeo_adversarial_glean_true \
	      bin/pgeo_gpu_sm86 bin/pgeo_gpu_sm75.cubin wasm/pgeo.wasm
