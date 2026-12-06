WASI_CC ?= clang
WASI_SYSROOT ?= /opt/wasi-libc
WASI_FLAGS = --target=wasm32-unknown-wasi --sysroot $(WASI_SYSROOT) \
	-nostartfiles -Wl,--import-memory -Wl,--export-table -Wl,--no-entry -Werror

.PHONY: all check-wasi clean

all: check-wasi dist/psoc5lp/chip.wasm dist/psoc5lp/chip.json \
	dist/pi-control/chip.wasm dist/pi-control/chip.json \
	dist/uart-level-shifter/chip.wasm dist/uart-level-shifter/chip.json

check-wasi:
	@test -f "$(WASI_SYSROOT)/include/stdio.h" || { \
		echo "WASI sysroot not found at $(WASI_SYSROOT); install a WASI SDK or set WASI_SYSROOT=/path/to/wasi-sysroot"; \
		exit 1; \
	}

dist/psoc5lp/chip.wasm: psoc5lp.chip.c wokwi-api.h
	mkdir -p $(@D)
	$(WASI_CC) $(WASI_FLAGS) -I. -o $@ $<

dist/psoc5lp/chip.json: psoc5lp.chip.json
	mkdir -p $(@D)
	cp $< $@

dist/pi-control/chip.wasm: pi-control.chip.c wokwi-api.h
	mkdir -p $(@D)
	$(WASI_CC) $(WASI_FLAGS) -I. -o $@ $<

dist/pi-control/chip.json: pi-control.chip.json
	mkdir -p $(@D)
	cp $< $@

dist/uart-level-shifter/chip.wasm: uart-level-shifter.chip.c wokwi-api.h
	mkdir -p $(@D)
	$(WASI_CC) $(WASI_FLAGS) -I. -o $@ $<

dist/uart-level-shifter/chip.json: uart-level-shifter.chip.json
	mkdir -p $(@D)
	cp $< $@

clean:
	rm -rf dist
