# The servers of the ssh self tests (docs/plans/22-servers.md): one sshd, an account per case.
# Only for tests/ssh/lab.sh, which listens on 127.0.0.1 and removes the container afterwards.
FROM debian:12-slim
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
      openssh-server sudo bash dash zsh fish tcsh busybox procps >/dev/null && rm -rf /var/lib/apt/lists/*
RUN ln -s /bin/busybox /usr/local/bin/ash && mkdir -p /run/sshd && ssh-keygen -A >/dev/null \
 && useradd -m -s /bin/bash dev  && echo 'dev:lab-pw-1' | chpasswd  && echo 'dev ALL=(ALL) ALL' > /etc/sudoers.d/dev \
 && useradd -m -s /bin/bash ops  && echo 'ops ALL=(ALL) NOPASSWD: ALL' > /etc/sudoers.d/ops \
 && useradd -m -s /bin/bash keyonly \
 && for s in bash:/bin/bash dash:/bin/dash zsh:/bin/zsh fish:/usr/bin/fish tcsh:/bin/tcsh ash:/usr/local/bin/ash; do \
      useradd -m -s "${s#*:}" "s_${s%%:*}"; done \
 && touch /home/s_zsh/.zshrc \
 && printf 'PasswordAuthentication no\nMatch User dev\n  PasswordAuthentication yes\n' > /etc/ssh/sshd_config.d/lab.conf \
 && : > /etc/motd
# many connections at once (the parts of a test run side by side): by default from the 10th not yet logged in on, some are dropped
RUN echo 'MaxStartups 200' > /etc/ssh/sshd_config.d/many.conf
COPY keys.sh /keys.sh
CMD ["/bin/sh", "/keys.sh"]
