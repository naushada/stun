SUMMARY = "Belledonne Communications utility library (needed by oRTP)"
HOMEPAGE = "https://github.com/BelledonneCommunications/bctoolbox"
LICENSE = "GPL-3.0-only"
LIC_FILES_CHKSUM = "file://LICENSE.txt;md5=ff3103b5db8ba4e2c66c511b7a73e407"

SRC_URI = "git://github.com/BelledonneCommunications/bctoolbox.git;protocol=https;nobranch=1"
# Release ${PV}; the commit is pinned because the tag is an annotated tag object.
SRCREV = "50c26d8b586b53c00fc36fe89d071fddb2437c80"

S = "${WORKDIR}/git"

inherit cmake pkgconfig

# No crypto back end and no tests: oRTP needs only logging and utilities.
EXTRA_OECMAKE = " \
    -DENABLE_MBEDTLS=OFF -DENABLE_POLARSSL=OFF -DENABLE_DECAF=OFF \
    -DENABLE_TESTS_COMPONENT=OFF -DENABLE_TESTS=OFF \
    -DENABLE_STATIC=OFF -DENABLE_STRICT=OFF \
"

FILES:${PN}-dev += "${datadir}/BCToolbox ${datadir}/bctoolbox"
