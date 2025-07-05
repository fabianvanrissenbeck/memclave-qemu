FROM ubuntu:jammy
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y python3 python3-pip python3-tomli python3-sphinx python3-sphinx-rtd-theme ninja-build libglib2.0-dev libgcrypt20-dev zlib1g-dev autoconf automake libtool bison flex libpixman-1-dev build-essential git
# ../configure --without-default-features --enable-kvm --enable-slirp --target-list="x86_64-softmmu"