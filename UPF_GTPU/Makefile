# 5G UPF Simulation Makefile
# Compiler and flags
CC = gcc
CFLAGS = -O2 -std=c99
LDFLAGS = -lpthread -lrt

# Directories
UPF_DIR = UPF
GNB_DIR = GNB
BUILD_DIR = build

# Source files
UPF_SRC = $(UPF_DIR)/upf.c
GNB_SRC = $(GNB_DIR)/gnb.c
HEADER = config.h

# Executables
UPF_TARGET = $(BUILD_DIR)/upf
GNB_TARGET = $(BUILD_DIR)/gnb

# Default target
all: $(UPF_TARGET) $(GNB_TARGET)

# Create build directory
$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Compile UPF
$(UPF_TARGET): $(UPF_SRC) $(HEADER) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I. -o $@ $(UPF_SRC) $(LDFLAGS)

# Compile gNB  
$(GNB_TARGET): $(GNB_SRC) $(HEADER) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I. -o $@ $(GNB_SRC) $(LDFLAGS)

# Debug builds with debug symbols and no optimization
debug: CFLAGS += -g -O0 -DDEBUG
debug: $(UPF_TARGET) $(GNB_TARGET)

# Install executables to current directory for easy execution
install: all
	cp $(UPF_TARGET) ./upf
	cp $(GNB_TARGET) ./gnb

# Clean build artifacts
clean:
	rm -rf $(BUILD_DIR)
	rm -f upf gnb

# Clean and rebuild
rebuild: clean all

# Run tests with different UE counts
test-small: install
	@echo "Testing with 10 UEs..."
	@echo "Start UPF in one terminal: ./upf 10"
	@echo "Start gNB in another terminal: ./gnb 10"

test-medium: install
	@echo "Testing with 50 UEs..."
	@echo "Start UPF in one terminal: ./upf 50"
	@echo "Start gNB in another terminal: ./gnb 50"

test-large: install
	@echo "Testing with 100 UEs..."
	@echo "Start UPF in one terminal: ./upf 100"
	@echo "Start gNB in another terminal: ./gnb 100"

# Help target
help:
	@echo "5G UPF Simulation Build System"
	@echo ""
	@echo "Available targets:"
	@echo "  all          - Build both UPF and gNB (default)"
	@echo "  debug        - Build with debug symbols"
	@echo "  install      - Copy executables to current directory"
	@echo "  clean        - Remove build artifacts"
	@echo "  rebuild      - Clean and rebuild"
	@echo "  test-small   - Setup for 10 UE test"
	@echo "  test-medium  - Setup for 50 UE test"
	@echo "  test-large   - Setup for 100 UE test"
	@echo "  help         - Show this help message"
	@echo ""
	@echo "Usage examples:"
	@echo "  make              # Build everything"
	@echo "  make install      # Build and copy to current dir"
	@echo "  make debug        # Build with debug info"
	@echo "  make test-medium  # Get ready for 50 UE test"

# Declare phony targets
.PHONY: all debug install clean rebuild test-small test-medium test-large help