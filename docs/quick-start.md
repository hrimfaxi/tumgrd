# Quick Start Guide

Get tumgrd up and running on your OpenWrt router in 5 minutes.

## Prerequisites

- OpenWrt router with SSH access
- Basic command line knowledge
- Tunnel server details (host, port, PSK)

## Step 1: Installation

### Copy Files to Router

```bash
# Copy daemon binary
scp tumgrd root@your-router:/usr/bin/

# Copy CLI tool
scp tumgr root@your-router:/usr/bin/

# Set permissions
ssh root@your-router "chmod 755 /usr/bin/tumgrd /usr/bin/tumgr"
```

### Create Database Directory

```bash
ssh root@your-router "mkdir -p /lib/tumgrd && chmod 755 /lib/tumgrd"
```

## Step 2: Basic Configuration

### Set Up ubus Access

```bash
# Create ACL file on router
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

## Step 3: Start the Daemon

### Manual Start (for testing)

```bash
# Start with default settings
ssh root@your-router "tumgrd --log-level=debug"

# Or start in background
ssh root@your-router "tumgrd --log-level=info &"
```

### Service Start (for production)

```bash
# If you have the init script installed
ssh root@your-router "service tumgrd start"
```

## Step 4: Register Your First Node

### Get Your Tunnel Details

You'll need:
- **Server Host:** Tunnel server IP or hostname
- **Server Port:** Tunnel server port (e.g., 14801)
- **Client Port:** Local port for tunnel (e.g., 1443)
- **PSK:** Pre-shared key for authentication
- **UID:** Unique identifier for this node

### Register the Node

```bash
# Register a basic node
ubus call tumgrd register '{
    "uid": "my-first-node",
    "server_host": "tunnel.example.com",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "your-pre-shared-key",
    "description": "My first tunnel node"
}'
```

### Verify Registration

```bash
# Check node status
ubus call tumgrd status
```

Expected output:
```json
{
    "status": "ok",
    "count": 1,
    "nodes": [
        {
            "uid": "my-first-node",
            "server_host": "tunnel.example.com",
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

## Step 5: Verify Operation

### Check IP Detection

```bash
# View daemon logs
ssh root@your-router "logread | grep tumgrd | tail -10"

# Look for IP detection messages
ssh root@your-router "logread | grep ipdetect"
```

### Force Reconciliation

```bash
# Force refresh all nodes
ubus call tumgrd refresh '{"all": true, "force": true}'

# Check status again
ubus call tumgrd status
```

## Common Operations

### Register Multiple Nodes

```bash
# Register node 1
ubus call tumgrd register '{
    "uid": "node-1",
    "server_host": "server1.example.com",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "psk1"
}'

# Register node 2
ubus call tumgrd register '{
    "uid": "node-2",
    "server_host": "server2.example.com",
    "client_port": 1444,
    "server_port": 14802,
    "psk": "psk2"
}'
```

### Update a Node

```bash
# Update existing node (same uid, server_host, server_port)
ubus call tumgrd register '{
    "uid": "my-first-node",
    "server_host": "tunnel.example.com",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "new-psk",
    "description": "Updated description"
}'
```

### Remove a Node

```bash
# Remove node
ubus call tumgrd deregister '{
    "uid": "my-first-node",
    "server_host": "tunnel.example.com",
    "server_port": 14801
}'
```

### View All Nodes

```bash
# List all nodes
ubus call tumgrd status
```

## Command Line Options

### Daemon Options

```bash
# Custom database location
tumgrd --database=/tmp/tumgrd.db

# Custom interval (seconds)
tumgrd --interval=120

# Debug logging
tumgrd --log-level=debug

# Enable XOR key generation
tumgrd --enable-xor

# Custom SO_MARK
tumgrd --fwmark=3
```

### CLI Tool Usage

```bash
# Show help
tumgr --help

# Register node
tumgr register --uid=test --server=192.168.1.100 --port=1443 --server-port=14801 --psk=secret

# List nodes
tumgr list

# Show status
tumgr status

# Refresh all
tumgr refresh --all --force
```

## Monitoring

### Check Service Status

```bash
# Is daemon running?
ps | grep tumgrd

# Service status (if using procd)
service tumgrd status
```

### View Logs

```bash
# Recent logs
logread | grep tumgrd | tail -20

# Real-time logs
logread -f | grep tumgrd
```

### Database Inspection

```bash
# View database
sqlite3 /lib/tumgrd/tumgrd.db

# List nodes
sqlite3 /lib/tumgrd/tumgrd.db "SELECT * FROM nodes;"

# Check node count
sqlite3 /lib/tumgrd/tumgrd.db "SELECT COUNT(*) FROM nodes;"
```

## Troubleshooting

### Common Issues

#### "Connection refused" when using ubus

```bash
# Check if daemon is running
ps | grep tumgrd

# Check ubus socket
ls -la /var/run/ubus/ubus.sock

# Restart daemon
service tumgrd restart
```

#### Node stuck in "syncing" status

```bash
# Check internet connectivity
ping 8.8.8.8

# Check IP detection
curl -s http://ip.3322.net/

# Force reconciliation
ubus call tumgrd refresh '{"all": true, "force": true}'
```

#### Registration fails with "Invalid argument"

```bash
# Check required fields
# Ensure uid, server_host, server_port, client_port, psk are provided

# Check port ranges
# Ports must be 1-65535
```

### Get Help

```bash
# Daemon help
tumgrd --help

# CLI help
tumgr --help

# View logs
logread | grep tumgrd
```

## Next Steps

### Advanced Configuration

- **Custom IP check URLs:** Use different IP detection services
- **XOR keys:** Enable traffic obfuscation
- **Memory limits:** Configure password hashing limits
- **Multiple nodes:** Register multiple tunnel endpoints

### Production Deployment

- **Service management:** Set up automatic startup
- **Logging:** Configure log rotation
- **Monitoring:** Set up health checks
- **Backups:** Regular database backups

### Learn More

- **API Reference:** `docs/api.md`
- **User Guide:** `docs/user-guide.md`
- **Troubleshooting:** `docs/troubleshooting.md`
- **Deployment:** `docs/deployment.md`

## Example: Complete Setup

Here's a complete example setting up tumgrd:

```bash
# 1. Install
scp tumgrd tumgr root@router:/usr/bin/
ssh root@router "chmod 755 /usr/bin/tumgrd /usr/bin/tumgr"

# 2. Create directories
ssh root@router "mkdir -p /lib/tumgrd"

# 3. Set up ACL
ssh root@router "cat > /usr/share/acl.d/hrimfaxi.json << 'EOF'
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

# 4. Start daemon
ssh root@router "tumgrd --log-level=info &"

# 5. Register node
ubus call tumgrd register '{
    "uid": "production-node",
    "server_host": "tunnel.mycompany.com",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "strong-secret-key",
    "description": "Production tunnel"
}'

# 6. Verify
ubus call tumgrd status
```

You now have a working tumgrd installation! The daemon will automatically detect IP changes and update your tunnel configurations.
