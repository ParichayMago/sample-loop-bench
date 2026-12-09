CC ?= cc
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra

APP = build/sample-loop-bench
UNIT = build/test_looper

all: $(APP)

$(APP): src/main.c src/looper.c src/looper.h
	@mkdir -p build
	$(CC) $(CFLAGS) $$(pkg-config --cflags gtk+-3.0 sdl2) -o $@ src/main.c src/looper.c \
		$$(pkg-config --libs gtk+-3.0 sdl2) -lm

$(UNIT): tests/test_looper.c src/looper.c src/looper.h
	@mkdir -p build
	$(CC) $(CFLAGS) $$(pkg-config --cflags sdl2) -Isrc -o $@ tests/test_looper.c src/looper.c \
		$$(pkg-config --libs sdl2) -lm

run: $(APP)
	$(APP) fixtures/reed.wav

test: $(APP) $(UNIT)
	$(UNIT)
	python3 tests/gui_test.py

clean:
	rm -rf build

.PHONY: all run test clean
