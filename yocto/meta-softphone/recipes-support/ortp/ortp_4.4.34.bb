SUMMARY = "oRTP, a Real-time Transport Protocol library"
HOMEPAGE = "https://github.com/BelledonneCommunications/ortp"
LICENSE = "GPL-3.0-only"
LIC_FILES_CHKSUM = "file://LICENSE.txt;md5=ff3103b5db8ba4e2c66c511b7a73e407"

SRC_URI = "git://github.com/BelledonneCommunications/ortp.git;protocol=https;nobranch=1"
# Release ${PV}; the commit is pinned because the tag is an annotated tag object.
SRCREV = "d5864f95e7a3e1f3f3c5bd390cc0131d543ed333"

S = "${WORKDIR}/git"

DEPENDS = "bctoolbox"

inherit cmake pkgconfig

EXTRA_OECMAKE = " \
    -DENABLE_TESTS=OFF -DENABLE_DOC=OFF -DENABLE_DEBUG_LOGS=OFF \
    -DENABLE_STATIC=OFF -DENABLE_STRICT=OFF -DENABLE_PERF=OFF \
"

FILES:${PN}-dev += "${datadir}/oRTP ${datadir}/ortp"
