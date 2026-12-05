# Runs the peer list script's tests: podman build server/peerlist
FROM python:3.12-slim
WORKDIR /app
COPY peerlist.py test_peerlist.py ./
RUN python -m unittest -v test_peerlist
