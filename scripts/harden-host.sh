#!/usr/bin/env bash
# Harden a freshly reinstalled Ubuntu host: key-only SSH, a non-root admin,
# ufw, fail2ban, and unattended security updates.
#
# Run as root on the new host after reinstalling the OS:
#   sudo bash harden-host.sh <admin-user> <path-to-public-key> [--docker] [--sip]
#
#   --docker  add <admin-user> to the docker group (root-equivalent access!)
#   --sip     also open 5060/udp+tcp, 5061/tcp, 80/tcp, 3478/udp, 5349/tcp,
#             30000-40000/udp for Kamailio/TURN/RTP
#
# The script never closes the session you are in; verify the new login in a
# second terminal before disconnecting.
set -euo pipefail

usage() {
  sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
  exit 1
}

[ "$(id -u)" -eq 0 ] || { echo "run as root: sudo bash $0 ..." >&2; exit 1; }
[ $# -ge 2 ] || usage

user="$1"
pubkey_file="$2"
shift 2
with_docker=0
with_sip=0
for arg in "$@"; do
  case "$arg" in
    --docker) with_docker=1 ;;
    --sip) with_sip=1 ;;
    *) usage ;;
  esac
done

[ -r "$pubkey_file" ] || { echo "cannot read $pubkey_file" >&2; exit 1; }
case "$(cat "$pubkey_file")" in
  ssh-ed25519*|ssh-rsa*|ecdsa-*) ;;
  *) echo "$pubkey_file does not look like an SSH public key" >&2; exit 1 ;;
esac

# 1. Admin user (no password: key-only), sudo, optional docker.
if ! id "$user" >/dev/null 2>&1; then
  adduser --disabled-password --gecos "" "$user"
fi
usermod -aG sudo "$user"
if [ "$with_docker" -eq 1 ] && getent group docker >/dev/null; then
  echo "WARNING: $user will be in group docker (root-equivalent)." >&2
  usermod -aG docker "$user"
fi

home="$(getent passwd "$user" | cut -d: -f6)"
install -d -m 0700 -o "$user" -g "$user" "$home/.ssh"
touch "$home/.ssh/authorized_keys"
grep -qF "$(cat "$pubkey_file")" "$home/.ssh/authorized_keys" ||
  cat "$pubkey_file" >> "$home/.ssh/authorized_keys"
chown "$user:$user" "$home/.ssh/authorized_keys"
chmod 0600 "$home/.ssh/authorized_keys"

# 2. SSH: keys only, no root password.
#
# sshd keeps the FIRST value it reads, and Ubuntu cloud images ship
# /etc/ssh/sshd_config.d/50-cloud-init.conf with "PasswordAuthentication yes".
# So this file is numbered 10 (read first) and the setting is also stripped
# from every other drop-in; the effective config is verified afterwards.
install -d -m 0755 /etc/ssh/sshd_config.d
rm -f /etc/ssh/sshd_config.d/99-hardening.conf
cat > /etc/ssh/sshd_config.d/10-hardening.conf <<'SSHD'
PasswordAuthentication no
KbdInteractiveAuthentication no
PermitRootLogin prohibit-password
MaxAuthTries 4
LoginGraceTime 20
X11Forwarding no
AllowAgentForwarding no
SSHD
for f in /etc/ssh/sshd_config.d/*.conf; do
  [ "$f" = /etc/ssh/sshd_config.d/10-hardening.conf ] && continue
  sed -i -E 's/^[[:space:]]*PasswordAuthentication[[:space:]].*/# disabled by harden-host.sh: &/' "$f"
done
sshd -t || { echo "sshd config invalid; aborting" >&2; exit 1; }
if sshd -T | grep -qi '^passwordauthentication yes'; then
  echo "PasswordAuthentication is still enabled; check sshd_config.d" >&2
  exit 1
fi

# 3. Firewall.
# Wait out a concurrent apt run (unattended-upgrades/cloud-init hold the lock
# for the first minutes after boot).
apt-get -o DPkg::Lock::Timeout=180 update -q
DEBIAN_FRONTEND=noninteractive apt-get -o DPkg::Lock::Timeout=180 install -y \
  ufw fail2ban unattended-upgrades
ufw --force reset >/dev/null
ufw default deny incoming >/dev/null
ufw default allow outgoing >/dev/null
ufw allow OpenSSH >/dev/null
if [ "$with_sip" -eq 1 ]; then
  for rule in "5060/udp" "5060/tcp" "5061/tcp" "80/tcp" "3478/udp" "5349/tcp"; do
    ufw allow "$rule" >/dev/null
  done
  ufw allow 30000:40000/udp >/dev/null
fi
ufw --force enable >/dev/null

# 4. fail2ban on SSH.
cat > /etc/fail2ban/jail.d/sshd.local <<'F2B'
[sshd]
enabled = true
maxretry = 5
findtime = 10m
bantime = 1h
F2B

# 5. Unattended security updates.
cat > /etc/apt/apt.conf.d/20auto-upgrades <<'AUTO'
APT::Periodic::Update-Package-Lists "1";
APT::Periodic::Unattended-Upgrade "1";
AUTO

systemctl enable --now fail2ban >/dev/null 2>&1 || true
systemctl reload ssh

groups_txt="sudo"
[ "$with_docker" -eq 1 ] && groups_txt="sudo + docker (root-equivalent)"
cat <<SUMMARY

Hardening applied.
  admin user : $user ($groups_txt)
  SSH        : key-only, root key-only, password auth disabled
  firewall   : ufw enabled ($( [ "$with_sip" -eq 1 ] && echo "SSH + SIP/TURN/RTP" || echo "SSH only" ))
  fail2ban   : sshd jail, 5 retries / 1h ban

Test in a SECOND terminal before closing this session:
  ssh -i <your-key> $user@<host>

Then: scp the repo, rebuild images from source, rotate every secret.
SUMMARY
