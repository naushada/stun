# Build and test image for the JavaFX softphone UI. Run from softphone/ui:
#   podman build -t softphone-ui .
FROM eclipse-temurin:25-jdk

ARG JAVAFX_VERSION=25
RUN set -e; \
    apt-get update && apt-get install -y --no-install-recommends curl xvfb xauth libgtk-3-0t64 libgl1 libxtst6 fonts-dejavu-core && rm -rf /var/lib/apt/lists/*; \
    case "$(dpkg --print-architecture)" in arm64) os=linux-aarch64 ;; amd64) os=linux ;; *) exit 1 ;; esac; \
    mkdir -p /opt/javafx; \
    for m in base graphics controls; do \
        curl -fsSL -o /opt/javafx/javafx-$m.jar \
          "https://repo1.maven.org/maven2/org/openjfx/javafx-$m/$JAVAFX_VERSION/javafx-$m-$JAVAFX_VERSION-$os.jar"; \
    done
ENV JAVAFX_LIB=/opt/javafx

WORKDIR /ui
COPY . .
RUN sh test.sh
