# Contributing to tumgrd

Thank you for your interest in contributing to tumgrd! This guide will help you get started with development and understand how to contribute effectively.

## Table of Contents

- [Getting Started](#getting-started)
- [Development Setup](#development-setup)
- [Code Style and Conventions](#code-style-and-conventions)
- [Making Changes](#making-changes)
- [Testing](#testing)
- [Submitting Changes](#submitting-changes)
- [Reporting Issues](#reporting-issues)
- [Code of Conduct](#code-of-conduct)

## Getting Started

### Prerequisites

Before contributing, ensure you have:

1. **C development experience** - The project is written in C11
2. **OpenWrt knowledge** - Understanding of ubus, libubox, and UCI
3. **SQLite3 familiarity** - Database operations are central to the project
4. **Git proficiency** - Version control is essential

### Development Environment

Set up your development environment:

```bash
# Clone the repository
git clone <repository-url>
cd tumgrd

# Install dependencies (Ubuntu/Debian)
sudo apt-get install build-essential cmake libsqlite3-dev

# Build the project
mkdir build && cd build
cmake ..
make
```

## Development Setup

### Building from Source

#### Native Compilation
```bash
# Debug build
cmake -DCMAKE_BUILD_TYPE=Debug ..
make

# Release build
cmake -DCMAKE_BUILD_TYPE=Release ..
make
```

#### Cross-Compilation
```bash
# One entry point per target; the SDK is picked on first run and cached
./openwrt-x86_64.sh
./openwrt-aarch64.sh
./openwrt-ramips.sh
```

### Project Structure

Understanding the project structure:

```
tumgrd/
├── src/                    # Source code
│   ├── main.c             # Entry point
│   ├── db.c               # Database operations
│   ├── reconcile.c        # State reconciliation
│   ├── runner.c           # Process execution
│   ├── ubus_if.c          # ubus interface
│   ├── ipdetect.c         # IP detection
│   ├── helper.c           # Utility functions
│   ├── log.h              # Logging macros
│   ├── log_impl.c         # Logging implementation
│   └── try.h              # Error handling macros
├── contrib/                # Contributed files
├── docs/                   # Documentation
├── tumgr                   # Shell CLI tool
├── CMakeLists.txt          # Build configuration
└── openwrt-*.cmake         # Cross-compilation toolchains
```

## Code Style and Conventions

### C Standards

- **C11 standard** - Use `-std=c11`
- **All warnings** - Enable `-Wall -Wextra`
- **No -Werror** - Warnings don't break the build
- **Consistent formatting** - Use the existing code style

### Error Handling

The project uses a custom error handling pattern defined in `try.h`:

```c
// Example function with proper error handling
int my_function() {
    int err = -1;
    
    // Try an operation
    try2(some_operation(), "some_operation failed");
    
    // Try another operation
    try2(another_operation(), "another_operation failed");
    
    // Success
    err = 0;
    
err_cleanup:
    // Cleanup code here
    return err;
}
```

**Key macros:**
- `try2(expr, ...)` - Jump to `err_cleanup` if expression returns negative
- `try2_p(expr, ...)` - Jump to `err_cleanup` if pointer expression returns NULL
- `err_cleanup(...)` - Jump to cleanup label with error message

### Database Operations

All database operations follow this pattern:

```c
int db_operation() {
    sqlite3_stmt *stmt = NULL;
    int err = -1;
    
    // 1. Prepare statement
    SQLITE_TRY(sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL), conn, "prepare");
    
    // 2. Bind parameters
    SQLITE_TRY(sqlite3_bind_text(stmt, 1, value, -1, SQLITE_TRANSIENT), conn, "bind");
    
    // 3. Execute
    SQLITE_TRY_STEP_DONE(sqlite3_step(stmt), conn, "step");
    
    // 4. Success
    err = 0;
    
err_cleanup:
    // 5. Finalize statement
    if (stmt) sqlite3_finalize(stmt);
    return err;
}
```

### Logging

Use the logging macros from `log.h`:

```c
#include "log.h"

// Different log levels
log_error("Error message: %s", details);
log_warn("Warning: %d", value);
log_info("Information: %s", data);
log_debug("Debug: %d", debug_value);
log_trace("Trace: %s", trace_data);
```

**Log levels:**
- `LOG_ERROR` - Errors only
- `LOG_WARN` - Warnings and errors
- `LOG_INFO` - Information, warnings, and errors
- `LOG_DEBUG` - Debug information
- `LOG_TRACE` - Detailed trace information

### Naming Conventions

- **Functions:** `lowercase_with_underscores`
- **Variables:** `lowercase_with_underscores`
- **Constants:** `UPPERCASE_WITH_UNDERSCORES`
- **Types:** `lowercase_with_underscores_t` (for typedefs)
- **Structs:** `struct lowercase_with_underscores`

### Code Formatting

- **Indentation:** 2 spaces
- **Line length:** 80 characters maximum
- **Braces:** Opening brace on same line
- **Comments:** C++ style (`//`) for single-line, C style (`/* */`) for multi-line

Example:
```c
int my_function(int param1, const char *param2) {
    if (param1 < 0) {
        log_error("Invalid param1: %d", param1);
        return -1;
    }
    
    // Process parameter
    for (int i = 0; i < param1; i++) {
        // Do something
    }
    
    return 0;
}
```

## Making Changes

### Branching Strategy

1. **Fork the repository** (if contributing externally)
2. **Create a feature branch:**
   ```bash
   git checkout -b feature/my-feature
   ```
3. **Make your changes**
4. **Test thoroughly**
5. **Submit a pull request**

### Commit Messages

Write clear, concise commit messages:

```
Brief description of change

Detailed explanation if needed. Wrap at 72 characters.

Fixes #123
```

**Examples:**
```
Add IPv6 support for IP detection

Implement IPv6 WAN address detection using TCP connect method.
This provides more reliable IPv6 detection than HTTP-based methods.

Fixes #45
```

```
Fix database constraint violation handling

Previously, constraint violations were treated as generic errors.
Now they're properly detected and logged with specific error messages.

Fixes #67
```

### Code Review Checklist

Before submitting, ensure:

- [ ] Code compiles without warnings
- [ ] All tests pass
- [ ] New features have documentation
- [ ] Error handling is complete
- [ ] Logging is appropriate
- [ ] Memory is properly managed
- [ ] No resource leaks
- [ ] Code follows style guidelines

## Testing

### Manual Testing

#### Database Testing
```bash
# Create test database
sqlite3 test.db < schema.sql

# Run database tests
./tumgrd --database=test.db --log-level=debug
```

#### ubus Testing
```bash
# Test registration
ubus call tumgrd register '{
    "uid": "test-node",
    "server_host": "192.168.1.100",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "test123"
}'

# Test status
ubus call tumgrd status

# Test deregistration
ubus call tumgrd deregister '{
    "uid": "test-node",
    "server_host": "192.168.1.100",
    "server_port": 14801
}'
```

#### IP Detection Testing
```bash
# Test IPv4 detection
./tumgrd --log-level=debug 2>&1 | grep ipdetect

# Test IPv6 detection
ubus call tumgrd register '{
    "uid": "ipv6-test",
    "ip_version": "ipv6",
    ...
}'
```

### Integration Testing

Test the complete workflow:

```bash
# 1. Start daemon
./tumgrd --database=/tmp/test.db --log-level=debug

# 2. Register node
ubus call tumgrd register '{
    "uid": "integration-test",
    "server_host": "192.168.1.100",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "test123"
}'

# 3. Check status
ubus call tumgrd status

# 4. Force refresh
ubus call tumgrd refresh '{"all": true, "force": true}'

# 5. Verify changes
ubus call tumgrd status

# 6. Cleanup
ubus call tumgrd deregister '{
    "uid": "integration-test",
    "server_host": "192.168.1.100",
    "server_port": 14801
}'
```

### Performance Testing

Test with multiple nodes:

```bash
# Register multiple nodes
for i in $(seq 1 10); do
    ubus call tumgrd register "{
        \"uid\": \"perf-test-$i\",
        \"server_host\": \"192.168.1.$((100 + i))\",
        \"client_port\": 1443,
        \"server_port\": 14801,
        \"psk\": \"test123\"
    }"
done

# Monitor performance
top | grep tumgrd
```

## Submitting Changes

### Pull Request Process

1. **Update documentation** for new features
2. **Add tests** if applicable
3. **Update changelog** if needed
4. **Write clear PR description**
5. **Reference related issues**

### PR Template

```markdown
## Description

Brief description of changes.

## Type of Change

- [ ] Bug fix
- [ ] New feature
- [ ] Documentation update
- [ ] Refactoring
- [ ] Other

## Testing

Describe how you tested the changes:

- [ ] Manual testing
- [ ] Automated tests
- [ ] Cross-compilation tested

## Checklist

- [ ] Code compiles without warnings
- [ ] All tests pass
- [ ] Documentation updated
- [ ] Code follows style guidelines
```

### Code Review

All submissions require code review:

1. **Automated checks** must pass
2. **At least one approval** required
3. **Address review comments**
4. **Squash commits** if requested

## Reporting Issues

### Bug Reports

When reporting bugs, include:

1. **Environment details:**
   - OpenWrt version
   - Architecture (x86_64, aarch64, ramips)
   - tumgrd version

2. **Steps to reproduce:**
   ```bash
   # Exact commands used
   tumgrd --log-level=debug
   ubus call tumgrd register '{...}'
   ```

3. **Expected behavior:**
   What you expected to happen.

4. **Actual behavior:**
   What actually happened.

5. **Logs:**
   ```bash
   logread | grep tumgrd | tail -50
   ```

6. **Database state:**
   ```bash
   sqlite3 /lib/tumgrd/tumgrd.db "SELECT * FROM nodes;"
   ```

### Feature Requests

When requesting features:

1. **Clear description** of the feature
2. **Use case** - Why is this needed?
3. **Proposed implementation** (if you have ideas)
4. **Alternatives considered**

## Code of Conduct

### Be Respectful

- Be kind and respectful to others
- Accept constructive criticism gracefully
- Focus on what's best for the community

### Be Collaborative

- Help others when you can
- Share knowledge and experience
- Work together towards common goals

### Be Professional

- Keep discussions focused and productive
- Avoid personal attacks
- Respect different viewpoints

## Development Tips

### Debugging

```bash
# Enable debug logging
tumgrd --log-level=debug

# Use GDB for debugging
gdb ./tumgrd

# Check for memory issues
valgrind --leak-check=full ./tumgrd
```

### Performance Profiling

```bash
# Profile with perf
perf record -g ./tumgrd
perf report

# Check system calls
strace -c ./tumgrd
```

### Database Debugging

```bash
# Enable SQLite logging
export SQLITE_LOG=1

# Check database integrity
sqlite3 /lib/tumgrd/tumgrd.db "PRAGMA integrity_check;"

# View query plans
sqlite3 /lib/tumgrd/tumgrd.db "EXPLAIN QUERY PLAN SELECT * FROM nodes;"
```

## Getting Help

### Resources

- **Source code:** `src/` directory
- **Documentation:** `docs/` directory
- **Build system:** `CMakeLists.txt`
- **Error handling:** `src/try.h`

### Communication

- **Issues:** Use GitHub issues for bugs and features
- **Discussions:** Use GitHub discussions for questions
- **Code review:** Use pull request comments

### Learning Resources

- **C programming:** C11 standard documentation
- **OpenWrt:** OpenWrt developer documentation
- **SQLite:** SQLite documentation
- **ubus:** OpenWrt ubus documentation

## License

By contributing to tumgrd, you agree that your contributions will be licensed under the project's license.

## Thank You!

Thank you for contributing to tumgrd! Your efforts help make tunnel management on OpenWrt routers better for everyone.
