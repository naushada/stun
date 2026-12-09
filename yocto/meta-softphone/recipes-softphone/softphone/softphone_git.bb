SUMMARY = "Softphone: SIP client, launcher and Wi-Fi helper"
LICENSE = "CLOSED"

# The source is the working tree of this repository, packed by build.sh into
# one archive (tracked and new files, without build output).
SRC_URI = " \
    file:///home/builduser/yocto/stun-src.tar.gz;subdir=stun-src \
    file://softphone.env \
    file://softphone-run \
    file://softphone-wifi-connect \
    file://softphone.service \
    file://softphone-wifi-connect.service \
    file://softphone-oled-run \
    file://softphone-account-seed \
    file://softphone-account-seed.service \
    file://softphone-oled.service \
    file://journald-softphone.conf \
    file://softphone-audio.conf \
    file://softphone-i2c.conf \
"
S = "${WORKDIR}/stun-src"

PV = "1.0"

DEPENDS = "libevent openssl lua sofia-sip ortp bctoolbox"
RDEPENDS:${PN} = "alsa-lib ca-certificates curl"

inherit cmake pkgconfig systemd

# Everything the install step lists must be built; the tests are built but
# never run here.
OECMAKE_TARGET_COMPILE = "all"
EXTRA_OECMAKE = "-DCMAKE_BUILD_TYPE=Release"

# Start at boot: the SIP client, and the step that joins the saved Wi-Fi network.
SYSTEMD_SERVICE:${PN} = "softphone.service softphone-wifi-connect.service softphone-oled.service softphone-account-seed.service"
SYSTEMD_AUTO_ENABLE = "enable"

do_install:append() {
    install -d ${D}${sysconfdir}/softphone
    install -m 0644 ${WORKDIR}/softphone.env ${D}${sysconfdir}/softphone/softphone.env

    install -d ${D}${libexecdir}
    install -m 0755 ${WORKDIR}/softphone-run ${D}${libexecdir}/softphone-run
    install -m 0755 ${WORKDIR}/softphone-wifi-connect ${D}${libexecdir}/softphone-wifi-connect
    install -m 0755 ${WORKDIR}/softphone-oled-run ${D}${libexecdir}/softphone-oled-run
    install -m 0755 ${WORKDIR}/softphone-account-seed ${D}${libexecdir}/softphone-account-seed

    install -d ${D}${systemd_system_unitdir}
    install -m 0644 ${WORKDIR}/softphone.service ${D}${systemd_system_unitdir}/
    install -m 0644 ${WORKDIR}/softphone-wifi-connect.service ${D}${systemd_system_unitdir}/
    install -m 0644 ${WORKDIR}/softphone-oled.service ${D}${systemd_system_unitdir}/
    install -m 0644 ${WORKDIR}/softphone-account-seed.service ${D}${systemd_system_unitdir}/

    # A USB headset is the default sound card.
    install -d ${D}${sysconfdir}/modprobe.d
    install -m 0644 ${WORKDIR}/softphone-audio.conf ${D}${sysconfdir}/modprobe.d/softphone-audio.conf

    # Load i2c-dev at boot, so that /dev/i2c-1 exists (the OLED bonnet).
    install -d ${D}${sysconfdir}/modules-load.d
    install -m 0644 ${WORKDIR}/softphone-i2c.conf ${D}${sysconfdir}/modules-load.d/softphone-i2c.conf

    # A log that survives reboots, at a bounded size.
    install -d ${D}${sysconfdir}/systemd/journald.conf.d
    install -m 0644 ${WORKDIR}/journald-softphone.conf ${D}${sysconfdir}/systemd/journald.conf.d/softphone.conf
}

FILES:${PN} += "${datadir}/stun ${sysconfdir}/softphone ${libexecdir} ${systemd_system_unitdir} ${sysconfdir}/systemd ${sysconfdir}/modprobe.d ${sysconfdir}/modules-load.d"
CONFFILES:${PN} += "${sysconfdir}/softphone/softphone.env"
