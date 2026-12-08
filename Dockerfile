FROM ubuntu:22.04

RUN apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y \
        build-essential cmake pkg-config libevent-dev libssl-dev liblua5.4-dev libsofia-sip-ua-dev libortp-dev libasound2 syslog-ng chrony ca-certificates curl && \
    rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY . .

RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j

CMD ["./build/stun-client"]
