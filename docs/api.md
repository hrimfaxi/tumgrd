# API Reference

This document describes the ubus interface provided by tumgrd, the tunnel manager daemon for OpenWrt routers.

## Overview

tumgrd exposes a ubus object named `tumgrd` with the following methods:
- `register` - Register or update a tunnel node
- `deregister` - Remove a tunnel node
- `refresh` - Force reconciliation of tunnel nodes
- `status` - Get status of all registered nodes
- `dump` - Alias of `status` (returns the same node list)

## Authentication and Authorization

Access to the tumgrd ubus interface is controlled by OpenWrt's ACL system. Create an ACL file at `/usr/share/acl.d/hrimfaxi.json`:

```json
{
    "user": "hrimfaxi",
    "access": {
        "tumgrd": {
            "methods": [ "*" ]
        }
    },
    "publish": [ "tumgrd" ]
}
```

## Methods

### register

Register a new tunnel node or update an existing one.

**Request:**
```json
{
    "uid": "string (required)",
    "server_host": "string (required)",
    "server_port": "integer (required, 1-65535)",
    "client_port": "integer (required, 1-65535)",
    "psk": "string (required)",
    "description": "string (optional)",
    "client_comment": "string (optional)",
    "memlimit": "integer (optional)",
    "ip_check_url": "string (optional)",
    "ip_version": "string (optional)",
    "xor": "string (optional)",
    "lifetime": "integer (optional)"
}
```

**Parameters:**
- `uid`: Unique identifier for the tunnel node
- `server_host`: Tunnel server hostname or IP address
- `server_port`: Tunnel server port number
- `client_port`: Local client port number
- `psk`: Pre-shared key for authentication
- `description`: Human-readable description
- `client_comment`: Client-side comment
- `memlimit`: Memory limit for password hashing (in bytes)
- `ip_check_url`: URL for IP detection (default: `http://ip.3322.net/`). Only plain
  `http://` is supported (or a bare host name, which is treated as http); `https://`
  and other schemes are rejected at register time, and responses must be globally
  routable addresses
- `ip_version`: IP version to use (`ipv4`, `ipv6`, or empty for auto)
- `xor`: XOR key for traffic obfuscation
- `lifetime`: XOR key lifetime in seconds, `0`..`2147483647`. `0` disables
  rotation, any other value must be at least `60`. When a node is created without
  this field it inherits the daemon's `--lifetime` setting (default `0`); when an
  existing node is updated without it, its current value is kept. Once the
  lifetime has elapsed since the last successful apply, the XOR key is rotated on
  the next reconcile

**Response:**
```json
{
    "status": "ok",
    "action": "created|updated",
    "applied": true|false,
    "uid": "string",
    "server_host": "string",
    "server_port": integer,
    "psk": "string",
    "client_port": integer,
    "description": "string",
    "client_comment": "string",
    "ip_check_url": "string",
    "ip_version": "string",
    "current_ip": "string",
    "node_status": "string",
    "created_at": integer,
    "last_updated": integer,
    "memlimit": integer,
    "xor": "string",
    "lifetime": integer,
    "expires_at": integer,
    "rotation_state": integer,
    "xor_key_pending": "string"
}
```

**Example:**
```bash
ubus call tumgrd register '{
    "uid": "my-node-01",
    "server_host": "192.168.1.100",
    "client_port": 1443,
    "server_port": 14801,
    "psk": "scinfaxi",
    "memlimit": 1024768,
    "description": "server",
    "client_comment": "my-node-01"
}'
```

**Notes:**
- If a node with the same `uid`, `server_host`, `server_port`, and `ip_version` exists, it will be updated
- If XOR is enabled in daemon configuration and this is a new node, a random XOR key will be generated
- The node will be immediately reconciled after registration, and the call waits
  for that reconcile to finish (synchronous). With a hung tunnel server or
  helper this can block for up to ~105 s (probe timeout plus the 90 s subprocess
  deadline)
- If reconciliation fails, the node is still stored in the database for later retry

### deregister

Remove a tunnel node from the system.

**Request:**
```json
{
    "uid": "string (required)",
    "server_host": "string (required)",
    "server_port": "integer (required)",
    "ip_version": "string (optional; must match the registered value, \"\" for auto)"
}
```

**Response:**
```json
{
    "status": "deleted|not_found|error|deleted_with_cleanup_errors",
    "message": "string (optional)",
    "server_deleted": true|false,
    "client_deleted": true|false,
    "db_deleted": true|false,
    "uid": "string",
    "server_host": "string",
    "server_port": integer,
    "psk": "string",
    "client_port": integer,
    "description": "string",
    "client_comment": "string",
    "ip_check_url": "string",
    "ip_version": "string",
    "current_ip": "string",
    "node_status": "string",
    "created_at": integer,
    "last_updated": integer,
    "memlimit": integer,
    "xor": "string",
    "lifetime": integer,
    "expires_at": integer,
    "rotation_state": integer,
    "xor_key_pending": "string"
}
```

**Example:**
```bash
ubus call tumgrd deregister '{
    "uid": "my-node-01",
    "server_host": "192.168.1.100",
    "server_port": 14801,
    "ip_version": ""
}'
```

**Notes:**
- `ip_version` is part of the node identity: it must be the value the node was
  registered with (`ipv4`, `ipv6`, or empty/omitted for auto). A missing field is
  read as `""`, so it only matches nodes registered in auto mode; any other node
  answers `not_found`
- The method attempts to clean up both server and client configurations
- Even if cleanup fails, the database record is removed
- Returns detailed status about what was successfully cleaned up

### refresh

Force reconciliation of tunnel nodes.

**Request:**
```json
{
    "all": "boolean (optional, default: false)",
    "force": "boolean (optional, default: false)",
    "uid": "string (optional)",
    "server_host": "string (optional)",
    "server_port": "integer (optional)",
    "ip_version": "string (optional)"
}
```

**Parameters:**
- `all`: If true, reconcile all registered nodes
- `force`: If true, force apply even if IP hasn't changed
- `uid`: Specific node to refresh (required if `all` is false)
- `server_host`: Server host (required if `all` is false)
- `server_port`: Server port (required if `all` is false)
- `ip_version`: IP version; must match the registered value (`""` for auto), same rule as `deregister`

**Response:**
```json
{
    "status": "started|ok|error|not_found",
    "scope": "all|one",
    "force": true|false,
    "note": "string (optional)",
    // For single node refresh, includes node details
}
```

**Examples:**
```bash
# Refresh all nodes
ubus call tumgrd refresh '{"all":true, "force": true}'

# Refresh specific node
ubus call tumgrd refresh '{
    "uid": "my-node-01",
    "server_host": "192.168.1.100",
    "server_port": 14801,
    "force": true
}'
```

**Notes:**
- When `all` is true, reconciliation runs asynchronously in the background:
  the call returns immediately with `"status": "started"` (or queues a forced
  round if one is already running). Poll `status` to observe results per node.
  `uid`, `server_host`, and `server_port` are ignored.
- When `all` is false, reconciliation runs synchronously and returns its result;
  `uid`, `server_host`, and `server_port` are required
- `all` refreshes no longer return `partial_error`; failures are logged and
  reflected in node `status`/`node_status`
- `force=true` applies configuration even if the IP hasn't changed
- `force=false` only applies if IP changed or node was in error state

### status

Get status of all registered tunnel nodes.

**Request:** No parameters required.

**Response:**
```json
{
    "status": "ok",
    "count": integer,
    "nodes": [
        {
            "uid": "string",
            "server_host": "string",
            "server_port": integer,
            "psk": "string",
            "client_port": integer,
            "description": "string",
            "client_comment": "string",
            "ip_check_url": "string",
            "ip_version": "string",
            "current_ip": "string",
            "node_status": "string",
            "created_at": integer,
            "last_updated": integer,
            "memlimit": integer,
            "xor": "string",
            "lifetime": integer,
            "expires_at": integer,
            "rotation_state": integer,
            "xor_key_pending": "string"
        }
    ]
}
```

**Example:**
```bash
ubus call tumgrd status
```

**Notes:**
- Returns all nodes in the database, ordered by server_host, server_port, uid
- Each node includes current IP address and status
- Timestamps are Unix epoch seconds

## Data Types

### Node Object

The node object contains the following fields:

| Field | Type | Description |
|-------|------|-------------|
| `uid` | string | Unique node identifier |
| `server_host` | string | Tunnel server hostname/IP |
| `server_port` | integer | Tunnel server port (1-65535) |
| `psk` | string | Pre-shared key |
| `client_port` | integer | Local client port (1-65535) |
| `description` | string | Human-readable description |
| `client_comment` | string | Client-side comment |
| `ip_check_url` | string | URL for IP detection (http:// only) |
| `ip_version` | string | IP version (ipv4/ipv6/empty) |
| `current_ip` | string | Currently detected public IP |
| `node_status` | string | Node status (active/error/syncing) |
| `created_at` | integer | Creation timestamp (Unix epoch) |
| `last_updated` | integer | Last update timestamp (Unix epoch) |
| `memlimit` | integer | Memory limit for password hashing |
| `xor` | string | XOR key for traffic obfuscation |
| `lifetime` | integer | XOR key lifetime in seconds; `0` disables rotation |
| `expires_at` | integer | `last_applied_at + lifetime`; omitted when `lifetime` is `0` (a new node already carries a `last_applied_at` from creation) |
| `rotation_state` | integer | `0` none, `1` pending on the server, `2` pending locally |
| `xor_key_pending` | string | Next XOR key while a rotation is in progress; omitted otherwise |

### Status Values

- `active` - Node is functioning normally
- `error` - Node encountered an error during last reconciliation
- `syncing` - Node is currently being reconciled

## Error Handling

All methods return appropriate ubus status codes:
- `UBUS_STATUS_OK` (0) - Success
- `UBUS_STATUS_INVALID_ARGUMENT` (7) - Invalid parameters
- `UBUS_STATUS_UNKNOWN_ERROR` (5) - Internal error

Error responses include a `status` field with additional details:
- `"error"` - General error
- `"not_found"` - Requested node not found
- `"stored_but_apply_failed"` - Node saved but reconciliation failed
- `"started"` - Bulk refresh was scheduled asynchronously (poll `status`)

## Events

tumgrd listens for network interface events to trigger automatic reconciliation:

- **Event:** `network.interface`
- **Action:** `ifup`
- **Behavior:** When a WAN interface comes up, tumgrd forces reconciliation of all nodes

This ensures tunnel configurations are updated when the router's public IP changes.

## Rate Limiting

tumgrd includes built-in rate limiting:
- Minimum reconciliation interval: 10 seconds
- Maximum reconciliation interval: 3600 seconds (1 hour)
- Default interval: 60 seconds
- Startup reconciliation delay: 3 seconds

## Security Considerations

- PSK and XOR keys are masked in debug logs
- Database is stored with restricted permissions
- ubus access is controlled by OpenWrt ACL system
- IP detection uses SO_MARK to bypass transparent proxies; a failed SO_MARK
  aborts the probe instead of probing without the mark
- Public IP detection is plain HTTP and unauthenticated: anyone on the path
  (or the probe server) can spoof a globally routable answer, which the
  daemon applies within one interval. Only point `ip_check_url` at a host
  you trust; HTTPS is not supported.
