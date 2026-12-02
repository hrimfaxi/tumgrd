# Troubleshooting Guide

This guide helps you diagnose and resolve common issues with tumgrd, the tunnel manager daemon for OpenWrt routers.

## Quick Diagnostics

### Check Daemon Status
```bash
# Is tumgrd running?
ps | grep tumgrd

# Check service status (if using procd)
service tumgrd status

# View recent logs
logread | grep tumgrd | tail -20
```

### Test Basic Functionality
```bash
# Test ubus connection
ubus list tumgrd

# Test registration
ubus call tumgrd register '{
    "uid": "test-node",
    "server_host": "192.168.1.100",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "test123"
}'

# Check status
ubus call tumgrd status
```

## Common Issues and Solutions

### 1. Daemon Won't Start

#### Symptoms
- `tumgrd` command fails
- Service won't start
- No process found with `ps | grep tumgrd`

#### Possible Causes
1. **Missing dependencies**
2. **Database permission issues**
3. **Invalid command line arguments**
4. **Port conflicts**

#### Solutions

**Check dependencies:**
```bash
# Verify SQLite3 is available
sqlite3 --version

# Check if required libraries exist
ldd /usr/bin/tumgrd
```

**Check database permissions:**
```bash
# Ensure database directory exists
ls -la /lib/tumgrd/

# Create if missing
mkdir -p /lib/tumgrd
chmod 755 /lib/tumgrd
```

**Verify command line:**
```bash
# Test with minimal options
tumgrd --help

# Try with explicit database path
tumgrd --database=/tmp/test.db
```

**Check for port conflicts:**
```bash
# See what's using common ports
netstat -tulpn | grep :1443
netstat -tulpn | grep :14801
```

### 2. ubus Connection Issues

#### Symptoms
- `ubus list tumgrd` returns nothing
- `ubus call` commands fail
- "Connection refused" errors

#### Possible Causes
1. **Daemon not running**
2. **Socket permission issues**
3. **ACL configuration missing**
4. **ubus socket not accessible**

#### Solutions

**Check daemon status:**
```bash
ps aux | grep tumgrd
```

**Verify socket exists:**
```bash
ls -la /var/run/ubus/ubus.sock
```

**Check ACL configuration:**
```bash
cat /usr/share/acl.d/hrimfaxi.json
```

**Test ubus directly:**
```bash
# List all ubus objects
ubus list

# Check tumgrd specifically
ubus -v list tumgrd
```

**Fix permissions:**
```bash
# Ensure user has access
chmod 666 /var/run/ubus/ubus.sock
```

### 3. Node Registration Fails

#### Symptoms
- `ubus call tumgrd register` returns error
- Node doesn't appear in status
- "Invalid argument" errors

#### Possible Causes
1. **Missing required fields**
2. **Invalid port numbers**
3. **Database constraints violated**
4. **Invalid IP version**

#### Solutions

**Check required fields:**
```bash
# Ensure all required fields are provided
ubus call tumgrd register '{
    "uid": "test",
    "server_host": "192.168.1.100",
    "server_port": 14801,
    "client_port": 1443,
    "psk": "secret"
}'
```

**Validate port ranges:**
```bash
# Ports must be 1-65535
echo "Server port: 14801"  # Valid
echo "Client port: 1443"   # Valid
echo "Invalid port: 70000" # Invalid
```

**Check database constraints:**
```bash
# View existing nodes
sqlite3 /lib/tumgrd/tumgrd.db "SELECT uid, server_host, server_port FROM nodes;"

# Check for conflicts
sqlite3 /lib/tumgrd/tumgrd.db "SELECT * FROM nodes WHERE uid='test';"
```

**Validate IP version:**
```bash
# Use correct IP version format
"ip_version": "ipv4"   # Correct
"ip_version": "ipv6"   # Correct
"ip_version": ""       # Auto-detect
"ip_version": "4"      # Also valid
```

### 4. IP Detection Fails

#### Symptoms
- Node status stuck in "syncing"
- "detect ip failed" in logs
- IP address not updating

#### Possible Causes
1. **No internet connectivity**
2. **IP check URL unreachable**
3. **Firewall blocking HTTP**
4. **DNS resolution failure**
5. **IPv6 connectivity issues**

#### Solutions

**Test internet connectivity:**
```bash
# Basic connectivity
ping -c 3 8.8.8.8

# DNS resolution
nslookup ip.3322.net
```

**Test IP check URL:**
```bash
# Manual HTTP request
curl -v http://ip.3322.net/

# Test with wget
wget -qO- http://ip.3322.net/
```

**Check firewall rules:**
```bash
# View firewall rules
iptables -L -n

# Check if HTTP is allowed
iptables -L OUTPUT -n | grep :80
```

**Test IPv6 connectivity:**
```bash
# Check IPv6 addresses
ip -6 addr show

# Test IPv6 connectivity
ping6 ipv6.baidu.com
```

**Use alternative IP check:**
```bash
# Register with custom IP check URL
ubus call tumgrd register '{
    "uid": "test",
    "ip_check_url": "http://icanhazip.com/",
    ...
}'
```

### 5. Tunnel Not Updating

#### Symptoms
- IP changes but tunnel configuration doesn't update
- Node shows old IP address
- "skip apply" in logs

#### Possible Causes
1. **IP unchanged**
2. **Force not set**
3. **Node in error state**
4. **Reconciliation not running**

#### Solutions

**Force reconciliation:**
```bash
# Force refresh all nodes
ubus call tumgrd refresh '{"all": true, "force": true}'

# Force refresh specific node
ubus call tumgrd refresh '{
    "uid": "test",
    "server_host": "192.168.1.100",
    "server_port": 14801,
    "force": true
}'
```

**Check node status:**
```bash
ubus call tumgrd status | grep -A5 "test"
```

**Review logs:**
```bash
logread | grep reconcile | tail -10
```

**Check reconciliation timer:**
```bash
# Verify daemon is running and timers are active
ps aux | grep tumgrd
```

### 6. Database Errors

#### Symptoms
- "database error" in logs
- Registration fails with DB errors
- Status returns empty

#### Possible Causes
1. **Disk space full**
2. **Database corruption**
3. **Permission issues**
4. **SQLite errors**

#### Solutions

**Check disk space:**
```bash
df -h
df -h /lib/tumgrd/
```

**Verify database integrity:**
```bash
sqlite3 /lib/tumgrd/tumgrd.db "PRAGMA integrity_check;"
```

**Repair database:**
```bash
# Backup first
cp /lib/tumgrd/tumgrd.db /lib/tumgrd/tumgrd.db.backup

# Repair
sqlite3 /lib/tumgrd/tumgrd.db "VACUUM;"
sqlite3 /lib/tumgrd/tumgrd.db "REINDEX;"
```

**Check permissions:**
```bash
ls -la /lib/tumgrd/
ls -la /lib/tumgrd/tumgrd.db
```

**Reset database:**
```bash
# Stop daemon
service tumgrd stop

# Backup and recreate
mv /lib/tumgrd/tumgrd.db /lib/tumgrd/tumgrd.db.old
mkdir -p /lib/tumgrd

# Restart daemon
service tumgrd start
```

### 7. Reconciliation Failures

#### Symptoms
- Nodes stuck in "error" status
- "server-add failed" in logs
- "reset local client failed" in logs

#### Possible Causes
1. **tuctl_client not working**
2. **ktuctl not working**
3. **Network issues**
4. **Invalid node configuration**

#### Solutions

**Test tuctl_client:**
```bash
# Check if tuctl_client exists
which tuctl_client

# Test manually
echo "server-add uid test port 1443 address 192.168.1.100" | tuctl_client psk secret server 192.168.1.100 server-port 14801 script -
```

**Test ktuctl:**
```bash
# Check if ktuctl exists
which ktuctl

# Test manually
ktuctl client-add address 192.168.1.100 port 1443 uid test
```

**Check network connectivity:**
```bash
# Test connection to server
telnet 192.168.1.100 14801

# Check routing
ip route show
```

**Validate node configuration:**
```bash
# Check node details
sqlite3 /lib/tumgrd/tumgrd.db "SELECT * FROM nodes WHERE uid='test';"
```

### 8. Performance Issues

#### Symptoms
- High CPU usage
- Slow response times
- System becomes unresponsive

#### Possible Causes
1. **Too frequent reconciliation**
2. **IP detection timeouts**
3. **Large number of nodes**
4. **Database issues**

#### Solutions

**Increase reconciliation interval:**
```bash
# Start with longer interval
tumgrd --interval=300
```

**Monitor resource usage:**
```bash
# CPU usage
top | grep tumgrd

# Memory usage
ps aux | grep tumgrd | awk '{print $5, $6}'

# Database size
ls -lh /lib/tumgrd/tumgrd.db
```

**Optimize IP detection:**
```bash
# Use faster IP check service
ubus call tumgrd register '{
    "uid": "test",
    "ip_check_url": "http://icanhazip.com/",
    ...
}'
```

**Clean up old nodes:**
```bash
# List all nodes
ubus call tumgrd status

# Remove unused nodes
ubus call tumgrd deregister '{"uid": "old-node", ...}'
```

### 9. Logging Issues

#### Symptoms
- No log output
- Logs not appearing
- Log level not working

#### Solutions

**Check log level:**
```bash
# Start with debug logging
tumgrd --log-level=debug
```

**View logs:**
```bash
# System log
logread | grep tumgrd

# Direct stderr
tumgrd 2>&1 | tee /tmp/tumgrd.log
```

**Check log configuration:**
```bash
# Verify log level setting
ps aux | grep tumgrd | grep log-level
```

## Advanced Troubleshooting

### Database Inspection

```bash
# View schema
sqlite3 /lib/tumgrd/tumgrd.db ".schema"

# List all nodes with details
sqlite3 /lib/tumgrd/tumgrd.db "SELECT uid, server_host, server_port, client_port, current_ip, status, last_updated FROM nodes;"

# Check for stuck nodes
sqlite3 /lib/tumgrd/tumgrd.db "SELECT uid, status, last_updated FROM nodes WHERE status != 'active';"

# View recent changes
sqlite3 /lib/tumgrd/tumgrd.db "SELECT uid, last_updated FROM nodes ORDER BY last_updated DESC LIMIT 10;"
```

### Network Debugging

```bash
# Check network interfaces
ip addr show

# View routing table
ip route show

# Check firewall rules
iptables -L -n -v

# Test connectivity
traceroute 192.168.1.100
```

### Process Debugging

```bash
# Check process details
ps aux | grep tumgrd

# View open files
lsof -p $(pgrep tumgrd)

# Check system calls
strace -p $(pgrep tumgrd) -e trace=network

# Monitor in real-time
watch -n 1 'ps aux | grep tumgrd'
```

### Memory Debugging

```bash
# Check memory usage
cat /proc/$(pgrep tumgrd)/status | grep -i memory

# View memory map
cat /proc/$(pgrep tumgrd)/maps

# Check for memory leaks (if valgrind available)
valgrind --leak-check=full tumgrd
```

## Recovery Procedures

### Complete Reset

If all else fails, perform a complete reset:

```bash
# 1. Stop the daemon
service tumgrd stop

# 2. Backup current state
cp -r /lib/tumgrd /lib/tumgrd.backup.$(date +%Y%m%d_%H%M%S)

# 3. Remove database
rm -f /lib/tumgrd/tumgrd.db

# 4. Recreate directory
mkdir -p /lib/tumgrd
chmod 755 /lib/tumgrd

# 5. Start daemon
service tumgrd start

# 6. Re-register nodes
ubus call tumgrd register '{
    "uid": "your-node",
    "server_host": "your-server",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "your-psk"
}'
```

### Database Migration

When upgrading tumgrd:

```bash
# 1. Backup database
cp /lib/tumgrd/tumgrd.db /lib/tumgrd/tumgrd.db.backup

# 2. Stop old daemon
service tumgrd stop

# 3. Install new binary
cp tumgrd /usr/bin/

# 4. Start new daemon (it will handle schema migration)
service tumgrd start

# 5. Verify nodes
ubus call tumgrd status
```

## Getting Help

### Collect Debug Information

When reporting issues, collect:

```bash
# System information
uname -a
cat /etc/openwrt_release

# tumgrd version
tumgrd --version 2>&1 || echo "No version flag"

# Recent logs
logread | grep tumgrd | tail -50

# Database state
sqlite3 /lib/tumgrd/tumgrd.db "SELECT * FROM nodes;"

# Process status
ps aux | grep tumgrd

# Network configuration
ip addr show
ip route show
```

### Enable Verbose Logging

For detailed debugging:

```bash
# Start with maximum logging
tumgrd --log-level=trace 2>&1 | tee /tmp/tumgrd-debug.log

# Or with debug logging
tumgrd --log-level=debug 2>&1 | tee /tmp/tumgrd-debug.log
```

### Common Log Messages

| Message | Meaning | Action |
|---------|---------|--------|
| `[reconcile] start uid=...` | Starting reconciliation | Normal operation |
| `[reconcile] detect ip failed` | IP detection failed | Check internet connectivity |
| `[reconcile] server-add failed` | Tunnel update failed | Check tuctl_client |
| `[db] upsert constraint violation` | Duplicate node | Check node parameters |
| `[ipdetect] HTTP status not 200` | IP check URL failed | Check URL accessibility |
| `[runner] failed to read stdout` | Process execution failed | Check tuctl_client/ktuctl |

This troubleshooting guide should help you resolve most issues with tumgrd. If problems persist, check the source code in `src/` for more detailed information about specific components.
