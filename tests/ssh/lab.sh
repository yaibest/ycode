#!/bin/bash
# A throwaway server for the ssh tests: `lab.sh up <dir>` starts it on 127.0.0.1 and writes <dir>/config (use with
# `ssh -F`), <dir>/id_ed25519 and an empty <dir>/known_hosts; `lab.sh down <dir>` removes the container.
# Never reads or writes ~/.ssh. Without docker: exit 77 (the caller says that it skipped).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
cmd=${1:-}; dir=${2:-}
[ -n "$dir" ] || { echo "usage: lab.sh up|down <dir>" >&2; exit 2; }
export PATH="$PATH:/usr/local/bin:/opt/homebrew/bin"
command -v docker >/dev/null && docker info >/dev/null 2>&1 || { echo "ssh lab: no docker here" >&2; exit 77; }
image=ycode-ssh-lab:2   # (another number when the Dockerfile changes)
case $cmd in
  up)
    mkdir -p "$dir"; chmod 700 "$dir"
    docker image inspect "$image" >/dev/null 2>&1 || docker build -q -t "$image" "$here" >/dev/null
    [ -f "$dir/id_ed25519" ] || ssh-keygen -q -t ed25519 -N '' -C ycode-lab -f "$dir/id_ed25519"
    id=$(docker run -d --rm --init --label ycode-ssh-lab=1 -e LAB_KEY="$(cat "$dir/id_ed25519.pub")" -p 127.0.0.1::22 "$image")
    echo "$id" > "$dir/container"
    port=$(docker port "$id" 22/tcp | head -1 | sed 's/.*://')
    echo "$port" > "$dir/port"; : > "$dir/known_hosts"
    { for u in dev ops keyonly s_bash s_dash s_zsh s_fish s_tcsh s_ash; do
        printf 'Host lab-%s\n  User %s\n' "$u" "$u"; done
      printf 'Host lab-*\n  HostName 127.0.0.1\n  Port %s\n' "$port"
      printf 'Host *\n  UserKnownHostsFile "%s/known_hosts"\n  GlobalKnownHostsFile /dev/null\n' "$dir"
      printf '  IdentityFile "%s/id_ed25519"\n  IdentitiesOnly yes\n  IdentityAgent none\n' "$dir"; } > "$dir/config"
    for _ in $(seq 50); do ssh-keyscan -p "$port" -T 2 127.0.0.1 2>/dev/null | grep -q . && exit 0; sleep 0.2; done
    echo "ssh lab: sshd did not answer" >&2; exit 1 ;;
  mate)   # one more account: the key logs in, sudo wants the password lab-pw-1 (locked: ui-check.sh's modes ask for it at once)
    docker exec "$(cat "$dir/container")" flock /run/mate.lock sh -c 'id mate >/dev/null 2>&1 || { useradd -m -s /bin/bash mate && echo "mate:lab-pw-1" | chpasswd && echo "mate ALL=(ALL) ALL" > /etc/sudoers.d/mate; }
      install -d -m 700 -o mate -g mate /home/mate/.ssh && install -m 600 -o mate -g mate /home/ops/.ssh/authorized_keys /home/mate/.ssh/authorized_keys' ;;
  down)
    [ -f "$dir/container" ] && docker rm -f "$(cat "$dir/container")" >/dev/null 2>&1 || true
    rm -f "$dir/container" ;;
  *) echo "usage: lab.sh up|down <dir>" >&2; exit 2 ;;
esac
