Name:           bitsquash
Version:        0.1.0
Release:        1%{?dist}
Summary:        Free archive manager for ZIP and 7-Zip archives
License:        GPL-3.0-or-later
URL:            https://kestermckinney.github.io/projects/bitsquash.html
Source0:        %{name}-%{version}.tar.gz
BuildRequires:  cmake >= 3.25
BuildRequires:  ninja-build
BuildRequires:  gcc-c++
BuildRequires:  qt6-qtbase-devel
BuildRequires:  qt6-qtwebengine-devel
BuildRequires:  qt6-qtpdf-devel
BuildRequires:  qt6-qtwebchannel-devel
BuildRequires:  openssl-devel
BuildRequires:  desktop-file-utils
BuildRequires:  appstream
Requires:       7zip
Requires:       hicolor-icon-theme
Recommends:     %{name}-gnome
Recommends:     %{name}-kde

%description
BitSquash creates, opens and edits ZIP and 7-Zip archives, and opens or
creates TAR, XAR and ISO archives. It works from its own window, from
GNOME Files and from the command line.

%package gnome
Summary:        GNOME Files and Sushi integration for BitSquash
Requires:       %{name} = %{version}-%{release}
Requires:       nautilus
Requires:       nautilus-python
Recommends:     sushi >= 51
Supplements:    nautilus

%description gnome
Adds BitSquash actions to the GNOME Files (Nautilus) context menu and a
read-only archive preview to GNOME Sushi 51+.

%package kde
Summary:        Dolphin integration for BitSquash
Requires:       %{name} = %{version}-%{release}
Requires:       dolphin
Supplements:    dolphin

%description kde
Adds BitSquash actions and presets to the Dolphin context menu.

%prep
%autosetup

%build
if [ -n "$BITSQUASH_QT_ROOT" ]; then
  export CMAKE_PREFIX_PATH="$BITSQUASH_QT_ROOT${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
fi
%cmake -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=%{_prefix} -DBITSQUASH_FETCH_7ZIP=OFF
%cmake_build

%install
%cmake_install

%check
desktop-file-validate %{buildroot}%{_datadir}/applications/org.bitsquash.BitSquash.desktop
appstreamcli validate --no-net %{buildroot}%{_datadir}/metainfo/org.bitsquash.BitSquash.metainfo.xml

%files
%license LICENSE THIRD_PARTY_NOTICES.md
%doc README.md
%{_bindir}/bitsquash
%{_bindir}/bitsquash-gui
%{_datadir}/applications/org.bitsquash.BitSquash.desktop
%{_datadir}/dbus-1/services/org.bitsquash.BitSquash.service
%{_datadir}/metainfo/org.bitsquash.BitSquash.metainfo.xml
%{_datadir}/icons/hicolor/scalable/apps/org.bitsquash.BitSquash.svg
%{_datadir}/icons/hicolor/256x256/apps/org.bitsquash.BitSquash.png
%{_datadir}/doc/bitsquash/LICENSE
%{_datadir}/doc/bitsquash/THIRD_PARTY_NOTICES.md

%files gnome
%{_datadir}/nautilus-python/extensions/bitsquash-nautilus.py
%{_prefix}/lib/sushi/plugins-1/bitsquash-sushi.js

%files kde
%{_datadir}/bitsquash/kde-integration

%changelog
* Wed Dec 30 2026 Paul McKinney <paul.mckinney@me.com> - 0.1.0-1
- Initial Linux package with GNOME Files and Sushi integration
