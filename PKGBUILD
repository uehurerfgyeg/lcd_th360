# Maintainer: neo
pkgname=jonsbo-display
pkgver=1.0.0
pkgrel=1
pkgdesc='Feed CPU/GPU temperature and usage to the JONSBO AIO cooler HID display (5131:2007)'
arch=('x86_64')
url='https://www.jonsbo.com'
license=('PolyForm-Noncommercial-1.0.0')
depends=('gcc-libs')
makedepends=('gcc')
optdepends=('nvidia-utils: NVIDIA GPU temperature and usage via nvidia-smi')
install=jonsbo-display.install
source=('jonsbo_hid.cpp'
        'jonsbo-display.service'
        'jonsbo-display.rules'
        'jonsbo-display.sysusers'
        'LICENSE')
sha256sums=(
            'b4a0076715fbf1786c3ac22e34c8689870cce9df338b5828749dbd5f6f40d94b'
            '14520481fbddbbf6ecaa88847a83c881c3eddd7cb2f27ef0c7d5741a71f715f2'
            '9450cbbd2a5a0daaf34386525efd0cf4123ef9d4950ff9c75bfa48a08e3ecfe9'
            '8cccbb1f414a32983cb1db3c8eca2f05ea533d631a248f0392f0d610d5e289c7'
            '1126322e2cc8d165adc4c792eeb195717de2bcc7b39be1ce77959d78e87ef685'
)

build() {
  cd "$srcdir"
  g++ ${CXXFLAGS} -std=c++17 -Wall -Wextra ${LDFLAGS} -o jonsbo-display jonsbo_hid.cpp
}

package() {
  cd "$srcdir"
  install -Dm755 jonsbo-display "$pkgdir/usr/bin/jonsbo-display"
  install -Dm644 jonsbo-display.service "$pkgdir/usr/lib/systemd/system/jonsbo-display.service"
  install -Dm644 jonsbo-display.rules "$pkgdir/usr/lib/udev/rules.d/70-jonsbo-display.rules"
  install -Dm644 jonsbo-display.sysusers "$pkgdir/usr/lib/sysusers.d/jonsbo-display.conf"
  install -Dm644 LICENSE "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
}
