SUMMARY = "Wi-Fi on wlan0: wpa_supplicant, DHCP and first-boot settings from the boot partition"
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://${COREBASE}/meta/files/common-licenses/MIT;md5=0835ade698e0bcf8506ecda2f7b4f302"

SRC_URI = " \
    file://softphone-wifi-seed \
    file://softphone-wifi-seed.service \
    file://wpa-wlan0-condition.conf \
    file://25-softphone-wlan.network \
"
S = "${WORKDIR}"

inherit systemd allarch

SYSTEMD_SERVICE:${PN} = "softphone-wifi-seed.service"
SYSTEMD_AUTO_ENABLE = "enable"

do_install() {
    install -d ${D}${libexecdir}
    install -m 0755 ${WORKDIR}/softphone-wifi-seed ${D}${libexecdir}/softphone-wifi-seed

    install -d ${D}${systemd_system_unitdir}
    install -m 0644 ${WORKDIR}/softphone-wifi-seed.service ${D}${systemd_system_unitdir}/

    install -d ${D}${systemd_system_unitdir}/wpa_supplicant@wlan0.service.d
    install -m 0644 ${WORKDIR}/wpa-wlan0-condition.conf \
        ${D}${systemd_system_unitdir}/wpa_supplicant@wlan0.service.d/condition.conf

    # Start wpa_supplicant on wlan0 at boot.
    install -d ${D}${sysconfdir}/systemd/system/multi-user.target.wants
    ln -sf ${systemd_system_unitdir}/wpa_supplicant@.service \
        ${D}${sysconfdir}/systemd/system/multi-user.target.wants/wpa_supplicant@wlan0.service

    install -d ${D}${sysconfdir}/systemd/network
    install -m 0644 ${WORKDIR}/25-softphone-wlan.network ${D}${sysconfdir}/systemd/network/
}

FILES:${PN} += "${libexecdir} ${systemd_system_unitdir} ${sysconfdir}/systemd"
RDEPENDS:${PN} = "wpa-supplicant"
