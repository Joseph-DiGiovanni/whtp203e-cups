%{!?_cups_serverbin:%global _cups_serverbin %{_prefix}/lib/cups}

Name:           whtp203e-cups
Version:        1.1.0
Release:        1%{?dist}
Summary:        CUPS driver for the Westinghouse WHTP203e thermal label printer
License:        MIT
URL:            https://github.com/Joseph-DiGiovanni/whtp203e-cups
Source0:        %{url}/archive/v%{version}/%{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  make
BuildRequires:  pkgconfig(cups)
BuildRequires:  python3
Requires:       cups

%description
Clean-room CUPS raster to TSPL2 filter (rastertowhtspl), PPD and USB quirks
for the Westinghouse WHTP203e direct thermal label printer.

%prep
%autosetup

%build
%if 0%{?suse_version}
%global pie_flags -fPIE -pie
%endif
%make_build CFLAGS="%{optflags} %{?pie_flags}" LDFLAGS="%{?build_ldflags}"

%check
make check

%install
%make_install

%files
%license LICENSE
%doc README.md docs/SPEC.md
%{_cups_serverbin}/filter/rastertowhtspl
%{_datadir}/cups/model/westinghouse/
%{_datadir}/cups/usb/whtp203e

%changelog
* Mon Dec 21 2026 Joseph DiGiovanni <good.yard7176@jdigi.net> - 1.1.0-1
- Terminate SET RIBBON commands with CRLF
- Apply the halftone algorithm each HalftoneType names
- Send DENSITY even when PrintSpeed is Normal
- Keep the printer's gap setting for 0 mm gaps and marks
- Report printer status to CUPS
* Sun Dec 20 2026 Joseph DiGiovanni <good.yard7176@jdigi.net> - 1.0.0-1
- Initial package
