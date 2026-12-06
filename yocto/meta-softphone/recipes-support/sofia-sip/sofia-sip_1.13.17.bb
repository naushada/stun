SUMMARY = "Sofia-SIP user agent library"
HOMEPAGE = "https://github.com/freeswitch/sofia-sip"
LICENSE = "LGPL-2.1-or-later"
LIC_FILES_CHKSUM = "file://COPYING;md5=03068f550c635f6520e0f0252da412fc"

SRC_URI = "git://github.com/freeswitch/sofia-sip.git;protocol=https;nobranch=1"
# Release v${PV}, pinned by commit.
SRCREV = "6198851a610b7889c17e2d98fb84617bc1dd7aec"

S = "${WORKDIR}/git"

DEPENDS = "openssl"

inherit autotools pkgconfig

# Only the user agent library is needed: no GLib, no test programs.
EXTRA_OECONF = "--without-glib --disable-stun --with-openssl"

# The libraries are not versioned in the usual way.
FILES_SOLIBSDEV = ""
FILES:${PN} += "${libdir}/libsofia-sip-ua.so*"
INSANE_SKIP:${PN} += "dev-so"
