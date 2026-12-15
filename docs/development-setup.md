# Development Setup

This guide explains how to set up the development environment for the tumgrd project, a tunnel manager daemon for OpenWrt routers.

## Prerequisites

### Required Tools
- C compiler (GCC or Clang)
- CMake 3.16 or higher
- SQLite3 development libraries
- OpenWrt SDK (for cross-compilation)
- libubox/libubus (OpenWrt IPC libraries; required by the daemon build, not by the host tests)

### Optional Tools
- Git (for version control)

## Building from Source

### Native Compilation (for development)

```bash
# Clone the repository
git clone <repository-url>
cd tumgrd

# Create build directory
mkdir build && cd build

# Configure with CMake
cmake ..

# Build
make
```

### Cross-Compilation for OpenWrt

One entry point per target architecture. They are thin wrappers around
`build.sh <arch>` and all write `build/tumgrd`.

#### For x86_64:
```bash
./openwrt-x86_64.sh
```

#### For AArch64 (ARM64):
```bash
./openwrt-aarch64.sh
```

#### For Ramips (MIPS):
```bash
./openwrt-ramips.sh
```

The SDK path is not hard-coded. The first run takes the single matching SDK
under `$HOME/temp/openwrt-sdk-*`, or asks with `gum` if there are several, and
caches the choice in `.sdk-<arch>.conf`. Re-select with
`./openwrt-aarch64.sh select`, or override a single run with
`OPENWRT_SDK=/path/to/sdk`.

## Development Dependencies

### SQLite3
The database layer requires SQLite3. Install it using your package manager:

```bash
# Ubuntu/Debian
sudo apt-get install libsqlite3-dev

# macOS
brew install sqlite3

# Arch Linux
sudo pacman -S sqlite
```

### OpenWrt Libraries (for full functionality)
For complete functionality including ubus and UCI support, you need the OpenWrt SDK. The build system will automatically detect these libraries if available.

## Project Structure

```
tumgrd/
├── src/                    # Source code (17 files, ~2800 lines)
│   ├── main.c             # Entry point and argument parsing
│   ├── db.c               # Database operations
│   ├── reconcile.c        # State reconciliation logic
│   ├── runner.c           # Process execution
│   ├── ubus_if.c          # ubus interface
│   ├── ipdetect.c         # IP detection
│   ├── helper.c           # Utility functions
│   ├── log.h              # Logging macros
│   ├── log_impl.c         # Logging implementation
│   └── try.h              # Error handling macros
├── contrib/                # Contributed files
│   ├── procd/             # OpenWrt init script
│   └── uci/               # UCI configuration
├── docs/                   # Documentation
├── tumgr                   # Shell CLI tool
├── CMakeLists.txt          # Build configuration
├── README.md               # Project overview
└── openwrt-*.cmake         # Cross-compilation toolchains
```

## Code Style and Conventions

### C Standards
- C11 standard (`-std=c11`)
- All warnings enabled (`-Wall -Wextra`)
- No `-Werror` (warnings don't break build)

### Error Handling
The project uses a custom error handling pattern defined in `try.h`:

```c
// Example usage
int err = -1;
try2(some_function(), "some_function failed");
// ... success path
err = 0;

err_cleanup:
    // Cleanup code
    return err;
```

Key macros:
- `try2(expr, ...)` - Jump to `err_cleanup` if expression returns negative
- `try2_p(expr, ...)` - Jump to `err_cleanup` if pointer expression returns NULL
- `err_cleanup(...)` - Jump to cleanup label with error message

### Database Operations
All database operations follow this pattern:
1. Prepare SQL statement
2. Bind parameters using `SQLITE_TRY` macro
3. Execute and check results
4. Finalize statement
5. Return 0 for success, 1 for "not found", -1 for error

### Logging
Use the logging macros from `log.h`:
```c
log_error("Error message: %s", details);
log_warn("Warning: %d", value);
log_info("Information: %s", data);
log_debug("Debug: %d", debug_value);
log_trace("Trace: %s", trace_data);
```

## Testing

### Manual Testing
The project includes a shell CLI tool `tumgr` for manual testing:

```bash
# Show help
./tumgr --help

# Test database operations
./tumgr db-test

# Test IP detection
./tumgr ip-test
```

### Database Testing
Test the SQLite database layer:
```bash
# Create test database
sqlite3 test.db < schema.sql

# Run database tests
./tumgr db-test --db=test.db
```

## Debugging

### GDB Debugging
```bash
# Build with debug symbols
cmake -DCMAKE_BUILD_TYPE=Debug ..
make

# Run with GDB
gdb ./tumgrd
```

### Logging
Enable debug logging:
```bash
./tumgrd --log-level=debug
```

### Database Inspection
```bash
# View database schema
sqlite3 /lib/tumgrd/tumgrd.db ".schema"

# List all nodes
sqlite3 /lib/tumgrd/tumgrd.db "SELECT * FROM nodes;"

# Check for specific node
sqlite3 /lib/tumgrd/tumgrd.db "SELECT * FROM nodes WHERE uid='test-node';"
```

## Common Development Tasks

### Adding a New Database Field
1. Update the schema in `db.c:tumgrd_db_init_schema()`
2. Add the field to `struct tumgrd_node` in `db.h`
3. Update `row_to_node()` to read the new column
4. Update `tumgrd_db_upsert_node()` to write the new field
5. Update any relevant queries

### Adding a New ubus Method
1. Define the policy in `ubus_if.c`
2. Implement the handler function
3. Add the method to `tumgrd_methods[]` array
4. Update the object type if needed

### Modifying IP Detection
1. Update `ipdetect.c:detect_public_ip()` for new detection logic
2. Modify `parse_url_host_path()` for new URL formats
3. Update `http_get_with_mark()` for new HTTP requirements

## Cross-Compilation Notes

### Toolchain Files
There is a single `openwrt.cmake`, shared by all targets. It takes
`-DOPENWRT_SDK_PATH=<sdk dir>` and `-DARCH=aarch64|x86_64|ramips`; the
per-platform scripts in the repo root fill both in for you.

### Library Dependencies
When cross-compiling, ensure the target system has:
- SQLite3 runtime library
- libubox/libubus (for ubus functionality)
- libuci (optional, for UCI support)

## Troubleshooting

### Common Build Issues

**SQLite3 not found:**
```bash
# Install development package
sudo apt-get install libsqlite3-dev
```

**OpenWrt libraries not found:**
The build will proceed without ubus/UCI support if these libraries are not available. This is normal for development builds.

**Cross-compilation fails:**
Ensure the OpenWrt SDK is properly installed and the toolchain file paths are correct.

### Runtime Issues

**Database permission errors:**
```bash
# Ensure the database directory exists and is writable
sudo mkdir -p /lib/tumgrd
sudo chmod 755 /lib/tumgrd
```

**ubus connection fails:**
Check that the ubus socket exists and has proper permissions:
```bash
ls -la /var/run/ubus/ubus.sock
```

## Contributing

### Code Style
- Follow existing code patterns
- Use the `try2` error handling macro
- Add appropriate logging
- Update documentation for new features

### Testing
- Test all database operations
- Verify ubus interface changes
- Test cross-compilation for all targets

### Documentation
- Update relevant documentation files
- Add examples for new features
- Document any breaking changes
