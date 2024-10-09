# Compiler and flags
CC = gcc
CFLAGS = -Wall -Wextra -O2

# Target executable
TARGET = fzgrep

# Source files
SRC = fzgrep.c

# Default rule: compile the program
all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $(TARGET) $(SRC)

# Clean rule: remove the compiled program
clean:
	rm -f $(TARGET)

.PHONY: all clean

