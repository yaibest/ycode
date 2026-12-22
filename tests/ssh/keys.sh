#!/bin/sh
# In the container: the test's public key (LAB_KEY) for every account that has no password, then sshd.
for u in ops keyonly s_bash s_dash s_zsh s_fish s_tcsh s_ash; do
  install -d -m 700 -o "$u" -g "$u" "/home/$u/.ssh"
  echo "$LAB_KEY" > "/home/$u/.ssh/authorized_keys"
  chown "$u:$u" "/home/$u/.ssh/authorized_keys"; chmod 600 "/home/$u/.ssh/authorized_keys"
  usermod -p '*' "$u"
done
exec /usr/sbin/sshd -D -e
