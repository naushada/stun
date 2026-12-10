# Builds the sip_phone library and runs its test, without the rest of the project:
#
#   podman build -f library/Dockerfile .          (from the repository root)
#
# The root Dockerfile builds everything, including the sip-client program.
FROM ubuntu:22.04

RUN apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y \
        build-essential cmake pkg-config libevent-dev libssl-dev liblua5.4-dev \
        libsofia-sip-ua-dev libortp-dev ca-certificates && \
    rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY . .

# Only the library and its test are built; the build fails if the test does.
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && \
    cmake --build build -j --target sip_phone sip-phone-test && \
    ctest --test-dir build -R sip-phone --output-on-failure
