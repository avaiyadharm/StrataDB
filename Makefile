BUILD ?= build-release
PYTHON ?= python3
JOBS ?= 4
PORT ?= 7410

.PHONY: build test debug sanitize tsan demo dataset benchmark browser https docker clean
build:
	cmake -S . -B "$(BUILD)" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DSTRATADB_BUILD_BENCHMARKS=ON
	cmake --build "$(BUILD)" --parallel $(JOBS)

test: build
	UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir "$(BUILD)" --output-on-failure --no-tests=error

debug sanitize tsan:
	cmake -S . -B build-$@ -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON $(if $(filter sanitize,$@),-DSTRATADB_SANITIZERS=ON) $(if $(filter tsan,$@),-DCMAKE_CXX_FLAGS=-fsanitize=thread)
	cmake --build build-$@ --parallel $(JOBS)
	UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-$@ --output-on-failure --no-tests=error $(if $(filter tsan,$@),-R 'sessions.(admission|ownership)|inspection.scheduler')

demo: build
	$(PYTHON) studio/demo.py --warehouse --server "$(BUILD)/stratadb_server" --port $(PORT)

dataset: build
	$(PYTHON) studio/demo.py --check --server "$(BUILD)/stratadb_server"

benchmark: build
	$(PYTHON) -u benchmarks/portfolio.py "$(BUILD)"

browser: build
	$(PYTHON) tests/studio_browser.py "$(BUILD)/stratadb_server"
	$(PYTHON) tests/browser_acceptance.py "$(BUILD)"

https: build
	$(PYTHON) tests/deployment_smoke.py "$(BUILD)"

docker:
	bash tests/docker_smoke.sh

clean:
	cmake --build "$(BUILD)" --target clean
