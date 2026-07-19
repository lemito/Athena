PYTHON_BIN := $(shell uv python find 3.12)

NPROC := $(shell nproc)

LINK_JOBS := $(shell expr $(NPROC) / 2)
ifeq ($(LINK_JOBS),0)
LINK_JOBS := 1
endif

CLANG_VERSION := 18
CC  := clang-$(CLANG_VERSION)
CXX := clang++-$(CLANG_VERSION)

.PHONY: all configure build clean

all: configure build

configure:
	cmake -B build \
	-G Ninja \
	-DCMAKE_C_COMPILER=$(CC) -DCMAKE_CXX_COMPILER=$(CXX) \
	-DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld" \
	-DCMAKE_SHARED_LINKER_FLAGS="-fuse-ld=lld" \
	-DCMAKE_BUILD_TYPE=RelWithDebInfo \
	-DCMAKE_CXX_FLAGS="-gsplit-dwarf -g1" \
	-DCMAKE_C_FLAGS="-gsplit-dwarf -g1" \
	-DCMAKE_JOB_POOLS="link_pool=$(LINK_JOBS)" \
	-DCMAKE_JOB_POOL_LINK=link_pool \
	-DUSERVER_PYTHON_PATH=$(PYTHON_BIN) \
	-DUSERVER_PIP_USE_UV=ON \
	-S .

build:
	cmake --build build --parallel $(NPROC)

clean:
	rm -rf build

start-test-*:
	ctest --test-dir build/services/* -V