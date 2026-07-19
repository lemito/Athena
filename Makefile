PYTHON_BIN := $(shell uv python find 3.12)

NPROC := $(shell nproc)

LINK_JOBS := $(shell expr $(NPROC) / 2)
ifeq ($(LINK_JOBS),0)
LINK_JOBS := 1
endif

CC  := clang-22
CXX := clang++-22

.PHONY: all configure build clean

all: configure build

configure:
	cmake -B build \
	-G Ninja \
	-DCMAKE_C_COMPILER=$(CC) -DCMAKE_CXX_COMPILER=$(CXX) \
	-DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld-22 -lbrotlicommon" \
	-DCMAKE_SHARED_LINKER_FLAGS="-fuse-ld=lld-22 -lbrotlicommon" \
	-DCMAKE_BUILD_TYPE=RelWithDebInfo \
	-DCMAKE_JOB_POOLS="link_pool=$(LINK_JOBS)" \
	-DCMAKE_JOB_POOL_LINK=link_pool \
	-DUSERVER_PYTHON_PATH=$(PYTHON_BIN) \
	-DPython3_EXECUTABLE=$(PYTHON_BIN) \
	-DUSERVER_PIP_USE_UV=ON \
	-DUSERVER_FORCE_DOWNLOAD_RE2=ON \
	-DUSERVER_DOWNLOAD_PACKAGE_RE2=ON \
	-DUSERVER_FORCE_DOWNLOAD_BOOST=ON \
	-DUSERVER_FEATURE_STACKTRACE=OFF \
	-S .

build:
	cmake --build build --parallel 2

clean:
	rm -rf build

start-test-*:
	ctest --test-dir build/services/* -V
