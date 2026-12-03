# r1xo Public Master Server Deployment

`backend/local_auth/master.py` is a single-file, Python 3 standard-library-only UDP master server with an optional read-only HTTP JSON API.

## 1. Host Setup (Ubuntu / Debian Linux)

```bash
sudo useradd --system --home-dir /opt/r1xo-master --shell /usr/sbin/nologin r1master
sudo install -d -o r1master -g r1master -m 0755 /opt/r1xo-master
sudo install -d -o root -g r1master -m 0750 /etc/r1xo-master

# Copy master.py and initial denylist
sudo install -o root -g r1master -m 0644 master.py /opt/r1xo-master/master.py
sudo install -o root -g r1master -m 0640 deny.txt.example /etc/r1xo-master/deny.txt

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
   and rebuild `r1-mod` (users can still override via `[r1-mod] master=` in `r1-mod.ini`).
4. Point dedicated servers via `+set sv_master1 master.yourdomain.tld:20810` or `start-server.ps1 -BindIp 0.0.0.0 -Master master.yourdomain.tld:20810`.

## 4. Day-to-Day Operations

- **Reload denylist without restart**: `sudo systemctl reload r1xo-master` (or simply edit `/etc/r1xo-master/deny.txt`; mtime changes are picked up within 5 seconds).
- **Health check**: `curl -s http://127.0.0.1:20811/health`
- **Live server list**: `curl -s http://127.0.0.1:20811/api/v1/servers`
