# Runs the tests: podman build server/enrol
FROM python:3.12-slim
RUN apt-get update && apt-get install -y --no-install-recommends lua5.4 && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY devices.py enrol.py service.py cleanup.py sip_logins.py test_devices.py test_enrol.py test_service.py test_cleanup.py test_sip_logins.py ./
RUN python -m unittest test_devices test_enrol test_service test_cleanup test_sip_logins
