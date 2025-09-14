# Makefile - Cross-platform shared memory library
# Supports Windows (MinGW/Cygwin) and Linux

# Detect OS
UNAME_S := $(shell uname -s 2>/dev/null || echo Windows)

# Compiler and base flags
CC = gcc
CFLAGS = -Wall -O2 -std=c11 -I./include
LDFLAGS =

# Platform detection and configuration
ifeq ($(UNAME_S),Linux)
    PLATFORM = LINUX
    CFLAGS += -DSPM_XP_LINUX
    LDFLAGS += -lrt -lpthread
    LIB_SRC = src/spm_xp_shm_posix.c
    COMMON_SRC = src/spm_xp_shm_common.c
    EXE_EXT =
else
    # Windows (MinGW/Cygwin)
    PLATFORM = WINDOWS
    CFLAGS += -DSPM_XP_WINDOWS
    LDFLAGS += -lkernel32
    LIB_SRC = src/spm_xp_shm_windows.c
    COMMON_SRC = src/spm_xp_shm_common.c
    EXE_EXT = .exe
    
    # Check for Cygwin
    ifdef CYGWIN
        CFLAGS += -DSPM_XP_CYGWIN -mwin32
        PLATFORM = CYGWIN
    else ifdef MINGW
        CFLAGS += -DSPM_XP_MINGW
        PLATFORM = MINGW
    endif
endif

# Output directory
BUILD_DIR = build

# Source files
LIB_HEADERS = include/spm_xp_shm.h
LIB_OBJS = $(BUILD_DIR)/$(basename $(LIB_SRC)).o $(BUILD_DIR)/spm_xp_shm_common.o

# Targets
STATIC_LIB = $(BUILD_DIR)/libspm_xp_shm.a
PRODUCER = $(BUILD_DIR)/spm_xp_producer$(EXE_EXT)
CONSUMER = $(BUILD_DIR)/spm_xp_consumer$(EXE_EXT)
TEST = $(BUILD_DIR)/spm_xp_test$(EXE_EXT)

# All targets
TARGETS = $(STATIC_LIB) $(PRODUCER) $(CONSUMER)

# Default target
all: $(BUILD_DIR) $(TARGETS)
	@echo "=================="
	@echo "Build complete for $(PLATFORM)"
	@echo "=================="
	@echo "Binaries in: $(BUILD_DIR)/"
	@echo "  Producer: spm_xp_producer$(EXE_EXT)"
	@echo "  Consumer: spm_xp_consumer$(EXE_EXT)"
	@echo "  Library:  libspm_xp_shm.a"

# Create build directory
$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Build static library
$(STATIC_LIB): $(LIB_OBJS)
	ar rcs $@ $^
	@echo "Built static library: $@"

# Build library object files
$(BUILD_DIR)/%.o: %.c $(LIB_HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/spm_xp_shm_common.o: $(COMMON_SRC) $(LIB_HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

# Build producer
$(PRODUCER): examples/spm_xp_producer.c $(STATIC_LIB)
	$(CC) $(CFLAGS) $< $(STATIC_LIB) -o $@ $(LDFLAGS)
	@echo "Built producer: $@"

# Build consumer
$(CONSUMER): examples/spm_xp_consumer.c $(STATIC_LIB)
	$(CC) $(CFLAGS) $< $(STATIC_LIB) -o $@ $(LDFLAGS)
	@echo "Built consumer: $@"

# Build test program
test: $(BUILD_DIR) $(BUILD_DIR)/test_spm_xp_shm$(EXE_EXT)

$(BUILD_DIR)/test_spm_xp_shm$(EXE_EXT): tests/test_spm_xp_shm.c $(STATIC_LIB)
	$(CC) $(CFLAGS) $< $(STATIC_LIB) -o $@ $(LDFLAGS)
	@echo "Built test program: $@"

# Run basic test
run-test: $(PRODUCER) $(CONSUMER)
	@echo "Starting interop test..."
	@echo "Launching producer..."
	$(PRODUCER) --count 10 --interval 500 &
	@sleep 1
	@echo "Launching consumer..."
	$(CONSUMER) --count 10
	@echo "Test completed"

# Run producer
run-producer: $(PRODUCER)
	$(PRODUCER)

# Run consumer
run-consumer: $(CONSUMER)
	$(CONSUMER)

# Clean build artifacts
clean:
	rm -rf $(BUILD_DIR)
	@echo "Cleaned build artifacts"

# Install (local)
install: all
	@echo "Installing to /usr/local..."
	sudo cp include/spm_xp_shm.h /usr/local/include/
	sudo cp $(STATIC_LIB) /usr/local/lib/
	sudo cp $(PRODUCER) /usr/local/bin/
	sudo cp $(CONSUMER) /usr/local/bin/
	@echo "Installation complete"

# Uninstall
uninstall:
	@echo "Uninstalling from /usr/local..."
	sudo rm -f /usr/local/include/spm_xp_shm.h
	sudo rm -f /usr/local/lib/libspm_xp_shm.a
	sudo rm -f /usr/local/bin/spm_xp_producer$(EXE_EXT)
	sudo rm -f /usr/local/bin/spm_xp_consumer$(EXE_EXT)
	@echo "Uninstallation complete"

# Build for specific platforms
mingw: clean
	$(MAKE) MINGW=1 all

cygwin: clean
	$(MAKE) CYGWIN=1 all

linux: clean
	$(MAKE) all

# Debug build
debug: CFLAGS += -g -DDEBUG
debug: clean all

# Release build with optimizations
release: CFLAGS += -O3 -DNDEBUG
release: clean all

# Help
help:
	@echo "XPlatform Shared Memory Library Makefile"
	@echo "========================================="
	@echo ""
	@echo "Targets:"
	@echo "  all          - Build library and programs (default)"
	@echo "  test         - Build test program"
	@echo "  run-test     - Run interop test"
	@echo "  run-producer - Run producer program"
	@echo "  run-consumer - Run consumer program"
	@echo "  clean        - Remove build artifacts"
	@echo "  install      - Install to /usr/local"
	@echo "  uninstall    - Remove from /usr/local"
	@echo ""
	@echo "Platform builds:"
	@echo "  mingw        - Build for MinGW"
	@echo "  cygwin       - Build for Cygwin"
	@echo "  linux        - Build for Linux"
	@echo ""
	@echo "Build types:"
	@echo "  debug        - Debug build with symbols"
	@echo "  release      - Release build with optimizations"
	@echo ""
	@echo "Variables:"
	@echo "  CC           - Compiler (default: gcc)"
	@echo "  CFLAGS       - Compiler flags"
	@echo "  LDFLAGS      - Linker flags"
	@echo ""
	@echo "Current platform: $(PLATFORM)"

.PHONY: all clean test run-test run-producer run-consumer install uninstall
.PHONY: mingw cygwin linux debug release help