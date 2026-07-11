PYTHON_BIN := $(shell uv python find 3.12)
NPROC :=4

.PHONY: all configure build clean

all: configure build

configure:
	cmake -B build \
	-DCMAKE_C_COMPILER=gcc-13 -DCMAKE_CXX_COMPILER=g++-13 \
	-DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld" -DCMAKE_SHARED_LINKER_FLAGS="-fuse-ld=lld" \
	-DCMAKE_BUILD_TYPE=Release \
	-DUSERVER_PYTHON_PATH=$(PYTHON_BIN) \
	-DUSERVER_PIP_USE_UV=ON \
	-S .

build:
	cmake --build build --parallel $(NPROC)

clean:
	rm -rf build
