PYTHON_BIN := $(shell uv python find 3.12)

.PHONY: all configure build clean

all: configure build

configure:
	cmake -B build \
		-DCMAKE_BUILD_TYPE=Release \
		-DUSERVER_PYTHON_PATH=$(PYTHON_BIN) \
		-DUSERVER_PIP_USE_UV=ON \
		-S .

build:
	cmake --build build --parallel $$(nproc)

clean:
	rm -rf build