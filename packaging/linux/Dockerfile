# The image tools/package-linux.sh builds the Linux packages in (on a Mac, or any machine with Docker).
# AlmaLinux 8: glibc 2.28, the oldest ycode supports (CLAUDE.md, libuv's tier 1), so the packages run on
# Debian 10+, Ubuntu 20.04+, RHEL/Alma/Rocky 8+, Fedora and the rest. CPack writes the .deb itself (no dpkg needed);
# rpmbuild makes the .rpm.
FROM almalinux:8
RUN dnf -y install gcc make cmake binutils libX11-devel rpm-build git && dnf clean all   # git: the unit tests (checkpoints) run before packaging
