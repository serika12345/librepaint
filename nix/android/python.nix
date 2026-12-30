# The Python runtime and the PyQt6 bindings that the Python plugins of the
# Android application load. The libraries follow the layout of nix/android:
# lib/libpython holds the interpreter that the system loads with the
# application, and share/python<version> holds the standard library and the
# extension modules, which the APK ships as assets and the application
# unpacks into its files directory before Python reads them.
{
  android,
  cross,
  libffi,
  pkgs,
  qtbase,
  sqlite,
  zlib,
}:

let
  inherit (pkgs) lib;
  autotools = cross.recipe { } cross.mkAutotoolsPackage;
  cmake = cross.recipe { } cross.mkCMakePackage;
  pythonVersion = lib.versions.majorMinor pkgs.python3.version;
  pythonDirectory = "python${pythonVersion}";

  # The interpreter of the build machine that runs SIP and PyQt-builder. The
  # target interpreter, the bindings and their generators have one version.
  hostPyqtPython = import ../pyqt6.nix {
    inherit lib;
    python = pkgs.python3;
  };
  hostPythonPackages = hostPyqtPython.pkgs;
  bindingGenerator = hostPyqtPython.withPackages (pythonPackages: [
    pythonPackages.pyqt-builder
    pythonPackages.sip
  ]);
  linkFlags = "-Wl,-z,max-page-size=16384 -Wl,--no-undefined";
in
rec {
  # The ssl and hashlib modules of Python link OpenSSL statically. Python
  # reads the certificate authorities of the system from SSL_CERT_DIR, which
  # plugins/extensions/pykrita sets.
  openssl = pkgs.stdenv.mkDerivation {
    pname = "openssl-android-${android.abi}";
    inherit (pkgs.openssl) version src;
    strictDeps = true;
    dontPatchELF = true;
    dontStrip = true;
    nativeBuildInputs = [ pkgs.perl ];
    configurePhase = ''
      runHook preConfigure
      export ANDROID_NDK_ROOT=${android.ndkRoot}
      export PATH="${android.toolBin}:$PATH"
      perl ./Configure android-${if android.cpu == "aarch64" then "arm64" else android.cpu} \
        -D__ANDROID_API__=${android.apiLevel} -fPIC \
        no-shared no-apps no-docs no-tests \
        --prefix="$out" --libdir=lib
      runHook postConfigure
    '';
    buildPhase = ''
      runHook preBuild
      make -j"$NIX_BUILD_CORES" build_libs
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      make install_dev
      runHook postInstall
    '';
    meta = { inherit (pkgs.openssl.meta) license; };
  };

  # The bz2 module of Python links libbz2 statically.
  bzip2 = cmake "bzip2" pkgs.bzip2 {
    preConfigure = ''
      cat > CMakeLists.txt <<'EOF'
      cmake_minimum_required(VERSION 3.22)
      project(bzip2 C)
      add_library(bz2 STATIC blocksort.c huffman.c crctable.c randtable.c compress.c decompress.c bzlib.c)
      set_target_properties(bz2 PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
      install(TARGETS bz2 ARCHIVE DESTINATION lib)
      install(FILES bzlib.h DESTINATION include)
      EOF
    '';
  };

  # The configure flags follow Android/android.py of CPython. The extension
  # modules link libpython because the application loads it without making
  # its symbols global.
  python = autotools "python" pkgs.python3 {
    dependencies = [
      bzip2
      libffi
      openssl
      sqlite
      zlib
    ];
    configureFlags = [
      "--with-build-python=${pkgs.python3}/bin/${pythonDirectory}"
      "--with-openssl=${openssl}"
      "--without-ensurepip"
      "--enable-shared"
      "--without-static-libpython"
      "--disable-test-modules"
    ];
    preConfigure = ''
      export CFLAGS="$CFLAGS -D__BIONIC_NO_PAGE_SIZE_MACRO"
      export BZIP2_CFLAGS="-I${bzip2}/include" BZIP2_LIBS="-L${bzip2}/lib -lbz2"
      export LIBSQLITE3_CFLAGS="-I${sqlite}/include" LIBSQLITE3_LIBS="-L${sqlite}/lib -lsqlite3"
      export LDFLAGS="$LDFLAGS -Wl,--build-id=sha1 -Wl,--no-rosegment ${linkFlags} -lm"
    '';
    # The application reads the standard library from its unpacked assets and
    # writes the bytecode caches there. The IDE, Tk, the demos, ensurepip and
    # the files for building against the interpreter stay out of the package.
    # The scripts of the standard library keep their interpreter lines, which
    # would otherwise name the interpreter of the build machine.
    dontPatchShebangs = true;
    postInstall = ''
      mkdir -p "$out/share"
      mv "$out/lib/${pythonDirectory}" "$out/share/${pythonDirectory}"
      (
        cd "$out/share/${pythonDirectory}"
        rm -r idlelib tkinter turtledemo ensurepip config-${pythonVersion}-*
        find . -name __pycache__ -prune -exec rm -r {} +
      )
      rm -r "$out/bin" "$out/share/man"
    '';
  };

  # setup.py of PyQt6-sip compiles every C file of the source into the
  # PyQt6.sip module.
  pyqt6Sip = pkgs.stdenv.mkDerivation {
    pname = "pyqt6-sip-android-${android.abi}";
    inherit (hostPythonPackages.pyqt6-sip) version src;
    strictDeps = true;
    dontConfigure = true;
    dontPatchELF = true;
    dontStrip = true;
    buildPhase = ''
      runHook preBuild
      ${android.clang} -shared -fPIC -O2 *.c \
        -I${python}/include/${pythonDirectory} \
        -L${python}/lib -l${pythonDirectory} ${linkFlags} -o sip.so
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      install -D sip.so "$out/share/${pythonDirectory}/site-packages/PyQt6/sip.so"
      runHook postInstall
    '';
    meta = { inherit (hostPythonPackages.pyqt6-sip.meta) license; };
  };

  # _built_modules names the modules that the bundled plugins and the krita
  # module import. PyQt-builder runs a test program of QtCore and QtGui to
  # find the disabled features, which the build machine cannot execute; the
  # lists below are the output of those programs for the Qt of
  # nix/android/qtbase.nix. The compile checks of the other modules are
  # skipped, because qmake links an Android program as a library that
  # PyQt-builder does not find. sip-install skips is_buildable for modules
  # named with --enable, so the module list lives in is_buildable.
  pyqt6 = pkgs.stdenv.mkDerivation {
    pname = "pyqt6-android-${android.abi}";
    inherit (hostPythonPackages.pyqt6) version src;
    strictDeps = true;
    dontConfigure = true;
    dontPatchELF = true;
    dontStrip = true;
    nativeBuildInputs = [ bindingGenerator ];

    postPatch = ''
      substituteInPlace project.py \
        --replace-fail \
          'from pyqtbuild import PyQtBindings, PyQtProject, QmakeTargetInstallable' \
          'from pyqtbuild import PyQtBindings as _PyQtBindings, PyQtProject, QmakeTargetInstallable

      class PyQtBindings(_PyQtBindings):
          _target_test_output = {
              "QtCore": ["shared"],
              "QtGui": ["PyQt_Metal", "PyQt_XCB", "PyQt_Wayland", "PyQt_Vulkan"],
          }

          _built_modules = ("QtCore", "QtGui", "QtWidgets", "QtXml")

          def is_buildable(self):
              if self.name not in self._built_modules:
                  return False
              return self.handle_test_output(self._target_test_output.get(self.name, []))' \
        --replace-fail \
          '        if self.license_dir is None:' \
          '        self.py_include_dir = "${python}/include/${pythonDirectory}"

              if self.license_dir is None:'
    '';

    # The target configuration of sysconfig gives the file name suffix of the
    # extension modules.
    buildPhase = ''
      runHook preBuild
      mkdir sysconfig
      ln -s ${python}/share/${pythonDirectory}/_sysconfigdata__android_${android.triple}.py sysconfig/
      export PYTHONPATH="$PWD/sysconfig"
      export _PYTHON_SYSCONFIGDATA_NAME=_sysconfigdata__android_${android.triple}
      export ANDROID_NDK_ROOT=${android.ndkRoot}
      sip-install \
        --verbose \
        --confirm-license \
        --qmake ${qtbase}/bin/qmake \
        --android-abi ${android.abi} \
        --jobs "$NIX_BUILD_CORES" \
        --target-dir "$out/share/${pythonDirectory}/site-packages" \
        --no-tools \
        --no-designer-plugin \
        --no-qml-plugin \
        --no-dbus-python \
        --qmake-setting 'QMAKE_LFLAGS += ${linkFlags}' \
        --qmake-setting 'LIBS += -L${python}/lib -l${pythonDirectory}'
      runHook postBuild
    '';
    # The SIP files serve binding generators on the build machine; the
    # application loads only the modules.
    installPhase = ''
      runHook preInstall
      rm -r "$out/share/${pythonDirectory}/site-packages/PyQt6/bindings"
      runHook postInstall
    '';
    meta = { inherit (hostPythonPackages.pyqt6.meta) license; };
  };

  # The interpreter of the build machine for the configure step of
  # LibrePaint: FindPyQt6 and the generator of the krita module read the SIP
  # files of the PyQt6 of the build machine.
  hostPython = hostPyqtPython.withPackages (pythonPackages: [
    pythonPackages.pyqt6
    pythonPackages.setuptools
    pythonPackages.sip
  ]);
}
