# The softphone with its screen shown in a web browser, to try it on a machine
# without a display for it. Build with softphone/try/run.sh.
FROM softphone-ui AS ui

FROM sofia:latest
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        xvfb xauth xdotool x11vnc novnc websockify ca-certificates \
        libgtk-3-0 libgl1 libxtst6 fonts-dejavu-core && \
    rm -rf /var/lib/apt/lists/*
COPY --from=ui /opt/java/openjdk /opt/java
COPY --from=ui /opt/javafx /opt/javafx
COPY --from=ui /ui/src /ui/src
RUN /opt/java/bin/javac --module-path /opt/javafx --add-modules javafx.controls -d /opt/softphone \
        /ui/src/softphone/*.java && \
    cp /ui/src/softphone/softphone.css /opt/softphone/softphone/
COPY start.sh pi-client.sh /
CMD ["sh", "/start.sh"]
