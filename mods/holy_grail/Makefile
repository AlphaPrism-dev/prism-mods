PYTHON ?= python3
.PHONY: build test arm web ui host parity
build: host web
host:
	$(PYTHON) tools/build.py host
web:
	$(PYTHON) tools/build.py web
test: host web
	$(PYTHON) tests/test_host.py
	node tests/parity.js
arm: host
	$(PYTHON) tools/build.py arm
	$(PYTHON) tests/test_arm.py
ui: web
	$(PYTHON) tests/test_ui.py
parity: web
	node tests/parity.js
