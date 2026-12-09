# r1xo Public Master Server Deployment

`backend/local_auth/master.py` is a single-file, Python 3 standard-library-only UDP master server with an optional read-only HTTP JSON API.

## 1. Host Setup (Ubuntu / Debian Linux)

```bash
sudo useradd --system --home-dir /opt/r1xo-master --shell /usr/sbin/nologin r1master
sudo install -d -o r1master -g r1master -m 0755 /opt/r1xo-master
sudo install -d -o root -g r1master -m 0750 /etc/r1xo-master

# Copy master.py and initial ACL/denylist files
sudo install -o root -g r1master -m 0644 master.py /opt/r1xo-master/master.py
sudo install -o root -g r1master -m 0640 deny.txt.example /etc/r1xo-master/deny.txt
sudo install -o root -g r1master -m 0640 access-include.txt.example /etc/r1xo-master/access-include.txt
sudo install -o root -g r1master -m 0640 access-exclude.txt.example /etc/r1xo-master/access-exclude.txt
sudo install -o root -g r1master -m 0640 publish-include.txt.example /etc/r1xo-master/publish-include.txt
sudo install -o root -g r1master -m 0640 publish-exclude.txt.example /etc/r1xo-master/publish-exclude.txt

# Install and start systemd service
sudo install -o root -g root -m 0644 r1xo-master.service /etc/systemd/system/r1xo-master.service
sudo systemctl daemon-reload
sudo systemctl enable --now r1xo-master
sudo journalctl -u r1xo-master -f
```

## 2. Firewall

Allow inbound UDP `20810` (master) and, if exposing the HTTP JSON API via Caddy/nginx, TCP `80`/`443`.
The reachability probe uses a second UDP socket (ephemeral by default; pass `--probe-port 20811` if your firewall requires a fixed outbound/stateful port).

### ufw
```bash
sudo ufw allow 20810/udp comment "r1xo master UDP"
sudo ufw allow 80/tcp comment "Caddy ACME"
sudo ufw allow 443/tcp comment "r1xo master HTTPS API"
```

### nftables (excerpt)
```nft
table inet filter {
    chain input {
        ct state established,related accept
        udp dport 20810 accept
        tcp dport { 80, 443 } accept
    }
}
```

## 3. DNS & Client / Server Cutover

1. Create an `A` record (300s TTL recommended) pointing e.g. `master.yourdomain.tld` to the VPS static IPv4.
2. Verify remotely with `smoke_test.py`:
   ```bash
   python3 smoke_test.py --master master.yourdomain.tld:20810 --http-url https://master.yourdomain.tld
   ```
3. Flip the default master in `r1xo` (`src/common/brand.h`):
   ```c
   #define R1_DEFAULT_MASTER "master.yourdomain.tld:20810"
   ```
   and rebuild `r1-mod` (users can still override via `[r1xo] master=` in `r1xo.ini`).
4. Point dedicated servers via `+set sv_master1 master.yourdomain.tld:20810` or `start-server.ps1 -BindIp 0.0.0.0 -Master master.yourdomain.tld:20810`.

## 4. Access & Publish Control (Whitelist / Blacklist)

The master enforces two independent ACL policies on top of the global `--deny-file` hard block:

- **Access control** (`--access-mode`, `--access-include[-file]`, `--access-exclude[-file]`): gates client queries (`getservers`, `getreach`). Approved publishers can still query `getreach <port>` for their own allowed server address.
- **Publish control** (`--publish-mode`, `--publish-include[-file]`, `--publish-exclude[-file]`): gates server registration (`heartbeat`, `infoResponse`, reachability probes) and live listing visibility. Removing a server from the publish policy hides and evicts it immediately on reload.

Each list accepts one IPv4 address (`203.0.113.5`), CIDR block (`203.0.113.0/24`), or `IP:port` (`203.0.113.5:28962`) per line (`#` comments ignored).

| Mode | Default | Include list | Exclude list |
|---|---|---|---|
| `whitelist` | Deny all (fail-closed) | Allows matching entries | Overrides `include` (carves out bans from an included CIDR) |
| `blacklist` | Allow all | Overrides `exclude` (exempts trusted IPs from an excluded CIDR) | Blocks matching entries |

The shipped `r1xo-master.service` defaults to `--publish-mode whitelist` and `--access-mode blacklist` for testing: add approved server IPs or `IP:port` entries to `/etc/r1xo-master/publish-include.txt` so spam/unapproved servers cannot list, while testers can still browse. Switch `--access-mode whitelist` to restrict browsing to testers in `/etc/r1xo-master/access-include.txt`, or switch `--publish-mode blacklist` when opening public hosting.

## 5. Day-to-Day Operations

- **Reload all ACLs/denylist without restart**: `sudo systemctl reload r1xo-master` (or simply edit any list file under `/etc/r1xo-master/`; mtime changes are picked up within 5 seconds and newly disallowed servers are evicted).
- **Health check (includes active policy modes & entry counts)**: `curl -s http://127.0.0.1:20811/health`
- **Live server list**: `curl -s http://127.0.0.1:20811/api/v1/servers`
