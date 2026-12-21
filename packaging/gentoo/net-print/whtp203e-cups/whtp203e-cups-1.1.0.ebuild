# Copyright 2026 Joseph DiGiovanni
# Distributed under the terms of the MIT License

EAPI=8

PYTHON_COMPAT=( python3_{12..14} )
inherit git-r3 python-any-r1 toolchain-funcs

DESCRIPTION="CUPS driver for the Westinghouse WHTP203e thermal label printer"
HOMEPAGE="https://github.com/Joseph-DiGiovanni/whtp203e-cups"
EGIT_REPO_URI="https://github.com/Joseph-DiGiovanni/whtp203e-cups.git"
EGIT_COMMIT="v${PV}"

LICENSE="MIT"
SLOT="0"
KEYWORDS="~amd64 ~arm64 ~x86"
IUSE="test"
RESTRICT="!test? ( test )"

DEPEND="net-print/cups"
RDEPEND="${DEPEND}"
BDEPEND="
	virtual/pkgconfig
	test? ( ${PYTHON_DEPS} )
"

pkg_setup() {
	use test && python-any-r1_pkg_setup
}

src_compile() {
	emake CC="$(tc-getCC)" PKG_CONFIG="$(tc-getPKG_CONFIG)"
}

src_test() {
	emake check
}

src_install() {
	emake DESTDIR="${D}" install
	einstalldocs
	dodoc docs/SPEC.md
}
