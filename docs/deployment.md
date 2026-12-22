# Deployment Guide

This guide explains how to deploy tumgrd, the tunnel manager daemon, on OpenWrt routers.

## Overview

tumgrd is designed to run on OpenWrt routers and manage tunnel node configurations. It provides:
- Automatic tunnel node registration and management
- Public IP detection (IPv4/IPv6)
- Automatic tunnel configuration updates when IP changes
- Self-healing through periodic reconciliation
- ubus interface for remote management

## System Requirements

### Minimum Requirements
- **Architecture:** x86_64, aarch64, or ramips (MIPS)
- **RAM:** 16MB available
- **Storage:** 1MB for binary + database
- **OS:** OpenWrt 19.07 or later

### Recommended Requirements
- **Architecture:** Any supported architecture
- **RAM:** 32MB or more
- **Storage:** 10MB for binary, database, and logs
- **OS:** OpenWrt 21.02 or later

### Dependencies
- **SQLite3:** For database storage
- **libubox/libubus:** Required for the daemon build (IPC); not needed for the host tests

## Installation Methods

### Method 1: Pre-built Packages

#### For Official OpenWrt Builds
```bash
# Update package list
opkg update

# Install tumgrd (if available in repository)
opkg install tumgrd
```

#### For Custom Builds
```bash
# Copy pre-built binary
scp tumgrd root@your-router:/usr/bin/

# Copy CLI tool
scp tumgr root@your-router:/usr/bin/

# Set permissions
ssh root@your-router "chmod 755 /usr/bin/tumgrd /usr/bin/tumgr"
```

### Method 2: Build from Source

#### Prerequisites
```bash
# Install build dependencies (on build machine)
sudo apt-get update
sudo apt-get install build-essential cmake git

# For cross-compilation, install OpenWrt SDK
# See: https://openwrt.org/docs/guide-developer/toolchain/install-buildsystem
```

#### Build Process
```bash
# Clone repository
git clone <repository-url>
cd tumgrd

# Build for target architecture
mkdir build && cd build
cmake -DCMAKE_TOOLCHAIN_FILE=../openwrt-<arch>.cmake ..
make

# Copy to router
scp tumgrd root@your-router:/usr/bin/
scp tumgr root@your-router:/usr/bin/
```

### Method 3: Using OpenWrt Build System

#### Add to OpenWrt Feed
```bash
# In OpenWrt build directory
cd feeds/packages/utils

# Create package directory
mkdir tumgrd

# Copy package Makefile
cp /path/to/tumgrd/contrib/openwrt/Makefile tumgrd/

# Update feeds
./scripts/feeds update -a
./scripts/feeds install -a

# Build package
make package/tumgrd/compile V=s
```

## Configuration

### Directory Structure

After installation, the following directories are used:

```
/lib/tumgrd/                    # Database and runtime data
├── tumgrd.db                   # SQLite database
/usr/bin/                       # Binary location
├── tumgrd                      # Daemon binary
└── tumgr                       # CLI tool
/etc/config/                    # UCI configuration (optional)
└── tumgrd                      # UCI config file
/usr/share/acl.d/              # ubus ACL files
└── hrimfaxi.json               # Access control
/etc/init.d/                    # Init scripts (optional)
└── tumgrd                      # procd init script
```

### Database Setup

#### Create Database Directory
```bash
# Create directory
mkdir -p /lib/tumgrd

# Set permissions
chmod 755 /lib/tumgrd

# Verify
ls -la /lib/tumgrd/
```

#### Database Location Options
- **Default:** `/lib/tumgrd/tumgrd.db`
- **Custom:** Use `--database` option
- **Temporary:** Use `/tmp/tumgrd.db` for testing

### UCI Configuration (Optional)

If your system supports UCI, create configuration:

```bash
# Create UCI config
uci set tumgrd.@tumgrd[0]=tumgrd
uci set tumgrd.@tumgrd[0].enabled=1
uci set tumgrd.@tumgrd[0].database='/lib/tumgrd/tumgrd.db'
uci set tumgrd.@tumgrd[0].interval=60
uci set tumgrd.@tumgrd[0].log_level='info'
uci commit tumgrd
```

### ACL Configuration

Create ACL file for ubus access:

```bash
# Create ACL directory if it doesn't exist
mkdir -p /usr/share/acl.d

# Create ACL file
cat > /usr/share/acl.d/hrimfaxi.json << 'EOF'
{
    "user": "hrimfaxi",
    "access": {
        "tumgrd": {
            "methods": [ "*" ]
        }
    },
    "publish": [ "tumgrd" ]
}
EOF

# Set permissions
chmod 644 /usr/share/acl.d/hrimfaxi.json
```

### Init Script (Optional)

For automatic startup, create procd init script:

```bash
cat > /etc/init.d/tumgrd << 'EOF'
#!/bin/sh /etc/rc.common

START=99
STOP=10

USE_PROCD=1

start_service() {
    procd_open_instance
    procd_set_param command /usr/bin/tumgrd
    procd_set_param respawn
    procd_close_instance
}

stop_service() {
    # Cleanup if needed
    :
}
EOF

# Make executable
chmod +x /etc/init.d/tumgrd

# Enable service
service tumgrd enable
```

## Service Management

### Starting the Daemon

#### Manual Start
```bash
# Start with default settings
tumgrd

# Start with custom options
tumgrd --database=/lib/tumgrd/tumgrd.db \
       --interval=60 \
       --log-level=info \
       --fwmark=2
```

#### Using Service Manager
```bash
# Start service
service tumgrd start

# Stop service
service tumgrd stop

# Restart service
service tumgrd restart

# Check status
service tumgrd status
```

### Command Line Options

| Option | Description | Default |
|--------|-------------|---------|
| `-d, --database PATH` | SQLite database path | `/lib/tumgrd/tumgrd.db` |
| `-i, --interval SEC` | Monitor interval (10-3600) | 60 |
| `-s, --socket PATH` | Unix socket path | system default |
| `--log-level LEVEL` | Log level: debug/info/warn/error | info |
| `--enable-xor` | Enable XOR key generation | disabled |
| `--disable-xor` | Disable XOR key generation | disabled |
| `--fwmark NUM` | SO_MARK value (0-255) | 2 |
| `-h, --help` | Show help | - |

### Environment Variables

tumgrd respects the following environment variables:

- `TUTUICMPTUNNEL_PWHASH_MEMLIMIT` - Memory limit for password hashing

## Network Configuration

### Firewall Rules

If you're using a firewall, ensure the following:

#### For IP Detection
```bash
# Allow HTTP outbound for IP detection
iptables -A OUTPUT -p tcp --dport 80 -j ACCEPT

# Allow DNS resolution
iptables -A OUTPUT -p udp --dport 53 -j ACCEPT
iptables -A OUTPUT -p tcp --dport 53 -j ACCEPT
```

#### For Tunnel Traffic
```bash
# Allow tunnel traffic (adjust ports as needed)
iptables -A INPUT -p udp --dport 1443 -j ACCEPT
iptables -A OUTPUT -p udp --dport 14801 -j ACCEPT
```

### SO_MARK Configuration

tumgrd uses SO_MARK to bypass transparent proxies:

```bash
# Check current fwmark
iptables -t mangle -L -n | grep MARK

# Add rule to bypass proxy for marked packets
iptables -t mangle -A PREROUTING -m mark --mark 2 -j ACCEPT
```

## Database Management

### Database Schema

tumgrd automatically creates the required schema:

```sql
CREATE TABLE IF NOT EXISTS nodes (
    uid TEXT NOT NULL,
    description TEXT,
    client_comment TEXT,
    created_at INTEGER,
    server_host TEXT NOT NULL,
    server_port INTEGER NOT NULL,
    psk TEXT NOT NULL,
    client_port INTEGER NOT NULL,
    memlimit INTEGER,
    ip_check_url TEXT DEFAULT 'ip.3322.net',
    ip_version TEXT NOT NULL DEFAULT '',
    current_ip TEXT,
    last_updated INTEGER,
    status TEXT DEFAULT 'active',
    xor_key TEXT,
    PRIMARY KEY (server_host, server_port, uid, ip_version),
    UNIQUE (server_host, server_port, client_port, ip_version)
);
```

### Database Maintenance

#### Regular Maintenance
```bash
# Check database integrity
sqlite3 /lib/tumgrd/tumgrd.db "PRAGMA integrity_check;"

# Vacuum database (reclaim space)
sqlite3 /lib/tumgrd/tumgrd.db "VACUUM;"

# Reindex database
sqlite3 /lib/tumgrd/tumgrd.db "REINDEX;"
```

#### Backup and Restore
```bash
# Backup database
cp /lib/tumgrd/tumgrd.db /lib/tumgrd/tumgrd.db.backup.$(date +%Y%m%d)

# Restore database
service tumgrd stop
cp /lib/tumgrd/tumgrd.db.backup.20260101 /lib/tumgrd/tumgrd.db
service tumgrd start
```

### Database Monitoring

```bash
# Check database size
ls -lh /lib/tumgrd/tumgrd.db

# Count nodes
sqlite3 /lib/tumgrd/tumgrd.db "SELECT COUNT(*) FROM nodes;"

# View recent activity
sqlite3 /lib/tumgrd/tumgrd.db "SELECT uid, last_updated FROM nodes ORDER BY last_updated DESC LIMIT 10;"
```

## Security Considerations

### File Permissions

```bash
# Binary permissions
chmod 755 /usr/bin/tumgrd
chmod 755 /usr/bin/tumgr

# Database permissions (holds PSKs and XOR keys; the daemon creates it 0600)
chmod 600 /lib/tumgrd/tumgrd.db
chmod 755 /lib/tumgrd

# ACL permissions
chmod 644 /usr/share/acl.d/hrimfaxi.json
```

### User Account

tumgrd must run as root. IP detection marks its probe sockets with
`SO_MARK`, which requires `CAP_NET_ADMIN`; `tuctl_client` and `ktuctl` also
need root to change routes and interfaces. Running the daemon as a
non-root user makes `SO_MARK` fail — and the daemon then refuses to probe
rather than risk sending the probe through the tunnel and reading the wrong
public IP — so node configuration would simply stop updating. Do not drop
privileges with `useradd`/`su` or procd's `user` option.

### Network Security

ubus (and its `tumgrd` object) is reachable only over its unix socket. Access
is granted by the OpenWrt ACL file above, not by packet filters: unix sockets
never traverse netfilter, so `iptables -p unix` rules do nothing.

### Encryption

- Use strong PSKs for tunnel authentication
- Enable XOR keys for additional obfuscation
- Public IP detection is plain HTTP by design (`ip_check_url`, default
  `http://ip.3322.net/`; HTTPS is not supported). The probe is neither
  encrypted nor authenticated: anyone on the path between the router and the
  probe server, including the probe server itself, can return any globally
  routable address, and tumgrd will apply it to every node within one
  interval (60s). The reserved-address filter only rejects private and
  special-purpose answers, not a spoofed public one. Point `ip_check_url` at
  a host you trust on the path, or accept that the public IP is visible in
  cleartext.

## Monitoring and Logging

### Log Configuration

#### Log Levels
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

#### Log Rotation
```bash
# Create logrotate configuration
cat > /etc/logrotate.d/tumgrd << 'EOF'
/var/log/tumgrd.log {
    daily
    missingok
    rotate 7
    compress
    delaycompress
    notifempty
    create 644 root root
}
EOF
```

### Health Checks

#### Service Health
```bash
# Check if service is running
pgrep tumgrd

# Check service status
service tumgrd status

# Check ubus connectivity
ubus list tumgrd
```

#### Database Health
```bash
# Check database integrity
sqlite3 /lib/tumgrd/tumgrd.db "PRAGMA integrity_check;"

# Check node count
sqlite3 /lib/tumgrd/tumgrd.db "SELECT COUNT(*) FROM nodes;"
```

#### Network Health
```bash
# Check IP detection
curl -s http://ip.3322.net/

# Check tunnel connectivity
ping -c 3 <tunnel-server-ip>
```

## Scaling Considerations

### Single Router Deployment

For a single router:
- Default configuration is sufficient
- Monitor resource usage
- Regular database maintenance

### Multiple Router Deployment

For multiple routers:
- Use consistent configuration
- Centralized logging (syslog)
- Database backup strategy
- Monitoring and alerting

### High Availability

For critical deployments:
- Multiple tunnel nodes per router
- Different tunnel servers
- Regular health checks
- Automatic failover

## Troubleshooting

### Common Issues

#### Service Won't Start
```bash
# Check logs
logread | grep tumgrd

# Check permissions
ls -la /usr/bin/tumgrd
ls -la /lib/tumgrd/

# Check dependencies
ldd /usr/bin/tumgrd
```

#### Database Errors
```bash
# Check disk space
df -h

# Check database integrity
sqlite3 /lib/tumgrd/tumgrd.db "PRAGMA integrity_check;"

# Check permissions
ls -la /lib/tumgrd/tumgrd.db
```

#### Network Issues
```bash
# Check connectivity
ping 8.8.8.8

# Check DNS
nslookup ip.3322.net

# Check firewall
iptables -L -n
```

### Recovery Procedures

#### Complete Reset
```bash
# Stop service
service tumgrd stop

# Backup database
cp /lib/tumgrd/tumgrd.db /lib/tumgrd/tumgrd.db.backup

# Remove database
rm /lib/tumgrd/tumgrd.db

# Restart service
service tumgrd start

# Re-register nodes
ubus call tumgrd register '{...}'
```

#### Database Recovery
```bash
# Stop service
service tumgrd stop

# Restore from backup
cp /lib/tumgrd/tumgrd.db.backup /lib/tumgrd/tumgrd.db

# Start service
service tumgrd start
```

## Performance Tuning

### Resource Optimization

#### Memory Usage
- Monitor with: `ps aux | grep tumgrd`
- Adjust interval if needed: `--interval=300`

#### CPU Usage
- Increase reconciliation interval
- Use efficient IP check URLs
- Limit number of nodes

#### Disk Usage
- Regular database vacuum
- Log rotation
- Monitor disk space

### Network Optimization

#### IP Detection
- Use reliable IP check services
- Cache IP detection results
- Use appropriate timeouts

#### Tunnel Management
- Batch operations when possible
- Use connection pooling (if available)
- Implement retry logic

## Backup and Recovery

### Regular Backups

```bash
#!/bin/sh
# /etc/cron.daily/tumgrd-backup

BACKUP_DIR="/lib/tumgrd/backups"
DATE=$(date +%Y%m%d)

mkdir -p $BACKUP_DIR
cp /lib/tumgrd/tumgrd.db $BACKUP_DIR/tumgrd.db.$DATE

# Keep only last 7 backups
ls -t $BACKUP_DIR/tumgrd.db.* | tail -n +8 | xargs rm -f
```

### Disaster Recovery

#### Full System Recovery
```bash
# 1. Reinstall tumgrd
opkg install tumgrd

# 2. Restore database
cp /backup/tumgrd.db /lib/tumgrd/tumgrd.db

# 3. Set permissions
chown tumgrd:tumgrd /lib/tumgrd/tumgrd.db

# 4. Start service
service tumgrd start

# 5. Verify nodes
ubus call tumgrd status
```

#### Partial Recovery
```bash
# 1. Stop service
service tumgrd stop

# 2. Restore specific node
ubus call tumgrd register '{
    "uid": "recovered-node",
    "server_host": "192.168.1.100",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "recovered-psk"
}'

# 3. Start service
service tumgrd start
```

## Upgrading

### Upgrade Process

#### Backup Current Installation
```bash
# Backup binary
cp /usr/bin/tumgrd /usr/bin/tumgrd.backup

# Backup database
cp /lib/tumgrd/tumgrd.db /lib/tumgrd/tumgrd.db.backup

# Backup configuration
cp /etc/config/tumgrd /etc/config/tumgrd.backup
```

#### Upgrade Binary
```bash
# Stop service
service tumgrd stop

# Replace binary
cp new-tumgrd /usr/bin/tumgrd
chmod 755 /usr/bin/tumgrd

# Start service
service tumgrd start
```

#### Verify Upgrade
```bash
# Check version
tumgrd --version

# Check service status
service tumgrd status

# Verify nodes
ubus call tumgrd status
```

### Rollback Procedure

```bash
# Stop service
service tumgrd stop

# Restore binary
cp /usr/bin/tumgrd.backup /usr/bin/tumgrd

# Restore database if needed
cp /lib/tumgrd/tumgrd.db.backup /lib/tumgrd/tumgrd.db

# Start service
service tumgrd start
```

## Support

### Getting Help

1. **Check logs:** `logread | grep tumgrd`
2. **Review documentation:** `docs/` directory
3. **Check source code:** `src/` directory
4. **Submit issues:** GitHub issues

### Reporting Issues

When reporting issues, include:
- OpenWrt version and architecture
- tumgrd version
- Steps to reproduce
- Relevant logs
- Database state (if applicable)

### Community Resources

- OpenWrt documentation
- GitHub repository
- Issue tracker
- Discussion forums
