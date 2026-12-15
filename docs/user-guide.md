# User Guide

This guide explains how to use tumgrd, the tunnel manager daemon for OpenWrt routers.

## Overview

tumgrd is a daemon that manages tunnel node configurations on OpenWrt routers. It provides:
- Automatic tunnel node registration and management
- Public IP detection (IPv4/IPv6)
- Automatic tunnel configuration updates when IP changes
- Self-healing through periodic reconciliation
- ubus interface for remote management

## Installation

### Prerequisites
- OpenWrt router with sufficient storage
- SSH access to the router
- Basic understanding of tunneling concepts

### Installation Steps

1. **Copy the binary:**
   ```bash
   scp tumgrd root@your-router:/usr/bin/
   ```

2. **Copy the CLI tool:**
   ```bash
   scp tumgr root@your-router:/usr/bin/
   ```

3. **Create database directory:**
   ```bash
   ssh root@your-router "mkdir -p /lib/tumgrd"
   ```

4. **Set up permissions:**
   ```bash
   ssh root@your-router "chmod 755 /usr/bin/tumgrd /usr/bin/tumgr"
   ```

### Configuration

#### UCI Configuration (Optional)
If your system supports UCI, create the configuration file:
```bash
ssh root@your-router "uci set tumgrd.@tumgrd[0]=tumgrd"
ssh root@your-router "uci set tumgrd.@tumgrd[0].enabled=1"
ssh root@your-router "uci commit tumgrd"
```

#### ACL Configuration
Create an ACL file for ubus access:
```bash
ssh root@your-router "cat > /usr/share/acl.d/hrimfaxi.json << 'EOF'
{
    \"user\": \"hrimfaxi\",
    \"access\": {
        \"tumgrd\": {
            \"methods\": [ \"*\" ]
        }
    },
    \"publish\": [ \"tumgrd\" ]
}
EOF"
```

## Basic Usage

### Starting the Daemon

#### Manual Start
```bash
# Start with default settings
tumgrd

# Start with custom options
tumgrd --database=/tmp/tumgrd.db --interval=120 --log-level=debug
```

#### Service Management
If using procd init script:
```bash
# Start the service
service tumgrd start

# Stop the service
service tumgrd stop

# Restart the service
service tumgrd restart

# Check service status
service tumgrd status
```

### Command Line Options

| Option | Description | Default |
|--------|-------------|---------|
| `-d, --database PATH` | SQLite database path | `/lib/tumgrd/tumgrd.db` |
| `-i, --interval SEC` | Monitor interval (10-3600 seconds) | 60 |
| `-s, --socket PATH` | Unix socket path | system default |
| `--log-level LEVEL` | Log level: debug/info/warn/error | info |
| `--enable-xor` | Enable XOR key generation | disabled |
| `--disable-xor` | Disable XOR key generation | disabled |
| `--fwmark NUM` | SO_MARK value (0-255) | 2 |
| `-h, --help` | Show help | - |

### Using the CLI Tool

The `tumgr` command provides a shell interface to the daemon:

```bash
# Show help
tumgr --help

# Register a new node
tumgr register --uid=my-node --server=192.168.1.100 --port=1443 --server-port=14801 --psk=secret

# List all nodes
tumgr list

# Show node status
tumgr status

# Refresh all nodes
tumgr refresh --all --force

# Deregister a node
tumgr deregister --uid=my-node --server=192.168.1.100 --server-port=14801
```

## Managing Tunnel Nodes

### Registering a Node

To register a new tunnel node:

```bash
ubus call tumgrd register '{
    "uid": "my-node-01",
    "server_host": "192.168.1.100",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "your-pre-shared-key",
    "description": "My tunnel node",
    "client_comment": "Primary connection"
}'
```

**Required parameters:**
- `uid`: Unique identifier for the node
- `server_host`: Tunnel server address
- `server_port`: Tunnel server port
- `client_port`: Local port for the tunnel
- `psk`: Pre-shared key for authentication

**Optional parameters:**
- `description`: Human-readable description
- `client_comment`: Client-side comment
- `memlimit`: Memory limit for password hashing
- `ip_check_url`: Custom URL for IP detection
- `ip_version`: Force IPv4 or IPv6
- `xor`: XOR key for traffic obfuscation
- `lifetime`: XOR key lifetime in seconds (`0` disables rotation, otherwise `60`-`2147483647`); omitted on create = daemon `--lifetime`, omitted on update = keep current value

### Viewing Node Status

```bash
# View all nodes
ubus call tumgrd status

# Example output:
{
    "status": "ok",
    "count": 2,
    "nodes": [
        {
            "uid": "my-node-01",
            "server_host": "192.168.1.100",
            "server_port": 14801,
            "client_port": 1443,
            "current_ip": "203.0.113.1",
            "node_status": "active",
            "created_at": 1625097600,
            "last_updated": 1625097660
        }
    ]
}
```

### Updating a Node

To update an existing node, simply register it again with the same `uid`, `server_host`, `server_port`, and `ip_version`:

```bash
ubus call tumgrd register '{
    "uid": "my-node-01",
    "server_host": "192.168.1.100",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "new-pre-shared-key",
    "description": "Updated description"
}'
```

### Removing a Node

To remove a tunnel node:

```bash
ubus call tumgrd deregister '{
    "uid": "my-node-01",
    "server_host": "192.168.1.100",
    "server_port": 14801
}'
```

The daemon will:
1. Remove the server configuration
2. Remove the client configuration
3. Delete the database record
4. Report cleanup status

## IP Detection

### How It Works

tumgrd automatically detects your router's public IP address:

1. **IPv4 Detection:** Uses HTTP GET to configured IP check URL
2. **IPv6 Detection:** Uses TCP connect method to external hosts
3. **Automatic Updates:** When IP changes, tunnel configurations are updated

### Custom IP Check URLs

You can configure custom IP check URLs per node:

```bash
ubus call tumgrd register '{
    "uid": "my-node",
    "server_host": "192.168.1.100",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "secret",
    "ip_check_url": "http://custom-ip-check.example.com/"
}'
```

**Requirements for custom URLs:**
- Must be HTTP (HTTPS not supported)
- Must return plain text IP address
- Should be accessible from the router

### IP Version Selection

You can force IPv4 or IPv6 detection:

```bash
# Force IPv4
ubus call tumgrd register '{
    "uid": "my-node",
    "ip_version": "ipv4",
    ...
}'

# Force IPv6
ubus call tumgrd register '{
    "uid": "my-node",
    "ip_version": "ipv6",
    ...
}'

# Auto-detect (default)
ubus call tumgrd register '{
    "uid": "my-node",
    "ip_version": "",
    ...
}'
```

## Reconciliation

### Automatic Reconciliation

tumgrd automatically reconciles tunnel configurations:

1. **Startup Reconciliation:** 3 seconds after daemon start
2. **Periodic Reconciliation:** Every 60 seconds (configurable)
3. **Event-Based Reconciliation:** When WAN interface comes up

### Manual Reconciliation

Force immediate reconciliation:

```bash
# Refresh all nodes
ubus call tumgrd refresh '{"all": true, "force": true}'

# Refresh specific node
ubus call tumgrd refresh '{
    "uid": "my-node-01",
    "server_host": "192.168.1.100",
    "server_port": 14801,
    "force": true
}'
```

### Reconciliation Process

For each node, tumgrd:

1. **Detects Public IP:** Gets current public IP address
2. **Compares with Stored:** Checks if IP has changed
3. **Applies if Needed:** Updates tunnel configuration if:
   - IP has changed
   - Node was in error state
   - Force reconciliation requested
4. **Updates Database:** Stores new IP and status

### Error Recovery

If reconciliation fails:
- Node status is set to "error"
- Next reconciliation will retry
- Force reconciliation can override error state

## Advanced Features

### XOR Key Generation

Enable automatic XOR key generation for traffic obfuscation:

```bash
# Start daemon with XOR enabled
tumgrd --enable-xor

# Register node (XOR key auto-generated)
ubus call tumgrd register '{
    "uid": "secure-node",
    "server_host": "192.168.1.100",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "secret"
}'
```

### Memory Limits

Configure memory limits for password hashing:

```bash
ubus call tumgrd register '{
    "uid": "my-node",
    "memlimit": 1024768,
    ...
}'
```

### SO_MARK Configuration

Configure SO_MARK to bypass transparent proxies:

```bash
# Use custom fwmark
tumgrd --fwmark=3

# Default fwmark is 2
```

## Monitoring and Logging

### Log Levels

```bash
# Debug logging (most verbose)
tumgrd --log-level=debug

# Information logging (default)
tumgrd --log-level=info

# Warning logging
tumgrd --log-level=warn

# Error logging (least verbose)
tumgrd --log-level=error
```

### Log Output

Logs are written to stderr with color coding:
- **Red:** Errors
- **Yellow:** Warnings
- **Green:** Information
- **Blue:** Debug
- **Gray:** Trace

### Database Inspection

```bash
# View database schema
sqlite3 /lib/tumgrd/tumgrd.db ".schema"

# List all nodes
sqlite3 /lib/tumgrd/tumgrd.db "SELECT * FROM nodes;"

# Check node status
sqlite3 /lib/tumgrd/tumgrd.db "SELECT uid, current_ip, status FROM nodes;"

# View recent updates
sqlite3 /lib/tumgrd/tumgrd.db "SELECT uid, last_updated FROM nodes ORDER BY last_updated DESC;"
```

## Troubleshooting

### Common Issues

#### Node Not Registering
**Symptoms:** Registration fails or node doesn't appear in status

**Solutions:**
1. Check if daemon is running: `ps | grep tumgrd`
2. Verify ubus connection: `ubus list tumgrd`
3. Check logs for errors: `logread | grep tumgrd`
4. Validate parameters: Ensure ports are in range 1-65535

#### IP Detection Fails
**Symptoms:** Node status stuck in "syncing" or "error"

**Solutions:**
1. Check internet connectivity: `ping 8.8.8.8`
2. Verify IP check URL: `curl http://ip.3322.net/`
3. Check firewall rules: Ensure OUTPUT chain allows HTTP
4. Review logs: `logread | grep ipdetect`

#### Tunnel Not Updating
**Symptoms:** IP changes but tunnel configuration doesn't update

**Solutions:**
1. Force reconciliation: `ubus call tumgrd refresh '{"all": true, "force": true}'`
2. Check node status: `ubus call tumgrd status`
3. Verify IP detection: Look for IP change in logs
4. Check tuctl_client/ktuctl: Ensure they're working

#### Database Errors
**Symptoms:** Registration fails with database errors

**Solutions:**
1. Check disk space: `df -h`
2. Verify database permissions: `ls -la /lib/tumgrd/`
3. Check database integrity: `sqlite3 /lib/tumgrd/tumgrd.db "PRAGMA integrity_check;"`
4. Repair database: `sqlite3 /lib/tumgrd/tumgrd.db "VACUUM;"`

### Performance Issues

#### High CPU Usage
**Causes:**
- Too frequent reconciliation
- IP detection timeouts
- Database issues

**Solutions:**
1. Increase interval: `tumgrd --interval=300`
2. Check network connectivity
3. Monitor database performance

#### Memory Usage
**Causes:**
- Large number of nodes
- Memory leaks (unlikely)

**Solutions:**
1. Monitor with: `ps aux | grep tumgrd`
2. Check node count: `ubus call tumgrd status`
3. Restart daemon if needed

### Debugging

#### Enable Debug Logging
```bash
tumgrd --log-level=debug 2>&1 | tee /tmp/tumgrd.log
```

#### Check Database State
```bash
# View all nodes
sqlite3 /lib/tumgrd/tumgrd.db "SELECT * FROM nodes;"

# Check for stuck nodes
sqlite3 /lib/tumgrd/tumgrd.db "SELECT uid, status, last_updated FROM nodes WHERE status != 'active';"
```

#### Test IP Detection
```bash
# Manual IP check
curl -s http://ip.3322.net/

# Test with SO_MARK
curl --interface eth0 http://ip.3322.net/
```

## Best Practices

### Node Management
1. **Use meaningful UIDs:** Choose descriptive, unique identifiers
2. **Regular Monitoring:** Check node status periodically
3. **Backup Database:** Regularly backup `/lib/tumgrd/tumgrd.db`
4. **Clean Up:** Remove unused nodes to reduce overhead

### Security
1. **Strong PSKs:** Use cryptographically strong pre-shared keys
2. **XOR Keys:** Enable XOR for additional obfuscation
3. **ACL Configuration:** Restrict ubus access appropriately
4. **Regular Updates:** Keep tumgrd updated

### Performance
1. **Reasonable Intervals:** Don't set interval too low (minimum 10s)
2. **Monitor Resources:** Watch CPU and memory usage
3. **Optimize IP Detection:** Use reliable IP check services
4. **Database Maintenance:** Periodically vacuum the database

## Examples

### Basic Setup
```bash
# Start daemon
tumgrd --log-level=info

# Register a node
ubus call tumgrd register '{
    "uid": "home-tunnel",
    "server_host": "tunnel.example.com",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "your-secret-key",
    "description": "Home office tunnel"
}'

# Check status
ubus call tumgrd status
```

### Multiple Nodes
```bash
# Register multiple nodes
for i in 1 2 3; do
    ubus call tumgrd register "{
        \"uid\": \"node-$i\",
        \"server_host\": \"tunnel$i.example.com\",
        \"client_port\": 1443,
        \"server_port\": 14801,
        \"psk\": \"secret-key-$i\"
    }"
done

# Refresh all
ubus call tumgrd refresh '{"all": true, "force": true}'
```

### Custom Configuration
```bash
# Start with custom settings
tumgrd \
    --database=/tmp/custom.db \
    --interval=120 \
    --log-level=debug \
    --enable-xor \
    --fwmark=3
```

## Support

For issues and questions:
1. Check the logs: `logread | grep tumgrd`
2. Review this documentation
3. Check the README.md file
4. Examine the source code in `src/`
