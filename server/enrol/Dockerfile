# Runs the tests: podman build server/enrol
FROM python:3.12-slim
RUN apt-get update && apt-get install -y --no-install-recommends lua5.4 && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY devices.py enrol.py test_devices.py test_enrol.py ./
RUN python -m unittest test_devices test_enrol
