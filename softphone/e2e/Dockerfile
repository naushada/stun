# Everything at once: launcher, JavaFX UI, SIP client, a Kamailio registrar and
# a peer. Needs the sofia and softphone-ui images; run.sh builds all three.
FROM softphone-ui AS ui

FROM sofia:latest
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        kamailio xvfb xauth xdotool imagemagick libgtk-3-0 libgl1 libxtst6 fonts-dejavu-core procps python3 && \
    rm -rf /var/lib/apt/lists/*
COPY --from=ui /opt/java/openjdk /opt/java
COPY --from=ui /opt/javafx /opt/javafx
COPY --from=ui /ui /ui
COPY chain.sh /chain.sh
CMD ["sh", "/chain.sh"]
