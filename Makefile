.PHONY: all configure build test test-dev build-low-memory test-low-memory agenthub-web

all: build

configure:
	cmake --preset release

build: configure
	cmake --build --preset release

test: build
	ctest --preset release

test-dev: build
	@test -n "$$YDB_ENDPOINT" || { echo 'Set YDB_ENDPOINT to an isolated dev database (host:port)'; exit 1; }
	PYTHONDONTWRITEBYTECODE=1 ATHENA_NATIVE_E2E=1 \
		cmake-build-release/venv-userver-default-clickhouse-kafka-ydb/bin/python3 \
		-m pytest -p no:cacheprovider -q tests/integration/test_dev_flow.py

build-low-memory:
	bash utils/run-limited.sh $(MAKE) build

test-low-memory:
	bash utils/run-limited.sh $(MAKE) test

agenthub-web:
	python3 utils/agenthub_web.py --project-root "$(CURDIR)"
