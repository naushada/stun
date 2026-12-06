SUMMARY = "Softphone: SIP client, launcher and Wi-Fi helper"
LICENSE = "CLOSED"

# The source is the working tree of this repository, packed by build.sh into
# one archive (tracked and new files, without build output).
SRC_URI = " \
    file:///home/builduser/yocto/stun-src.tar.gz;subdir=stun-src \
    file://softphone.env \
"
S = "${WORKDIR}/stun-src"

PV = "1.0"

DEPENDS = "libevent openssl lua sofia-sip ortp bctoolbox"
RDEPENDS:${PN} = "alsa-lib ca-certificates"

inherit cmake pkgconfig

# Everything the install step lists must be built; the tests are built but
# never run here.
OECMAKE_TARGET_COMPILE = "all"
EXTRA_OECMAKE = "-DCMAKE_BUILD_TYPE=Release"

do_install:append() {
    install -d ${D}${sysconfdir}/softphone
    install -m 0644 ${WORKDIR}/softphone.env ${D}${sysconfdir}/softphone/softphone.env
}

FILES:${PN} += "${datadir}/stun ${sysconfdir}/softphone"
CONFFILES:${PN} += "${sysconfdir}/softphone/softphone.env"
