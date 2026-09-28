CC       := gcc
CFLAGS   := -Wall -Wextra -O3 -fopenmp
SRC_DIR  := src
BUILD_DIR:= build
TARGET   := $(BUILD_DIR)/fzgrep
SRCS     := $(SRC_DIR)/fzgrep.c

PREFIX   ?= $(HOME)/home-env-definitive

.PHONY: all clean install test

all: $(TARGET)

$(TARGET): $(SRCS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $<

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

clean:
	rm -rf $(BUILD_DIR)

install: all
	install -Dm755 $(TARGET) $(PREFIX)/bin/fzgrep

test: all
	@bash tests/test.sh
