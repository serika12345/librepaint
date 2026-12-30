# The Python runtime and the PyQt6 bindings that the Python plugins of the
# iPadOS application load. The application links its plugins into the
# executable, and the Qt of nix/ios/qt.nix is static, so the interpreter, its
# extension modules and the bindings are static libraries that the executable
# links as well. share/python<version> holds the pure Python part of the standard
# library and of PyQt6, which the application carries in its bundle.
{
  cross,
  expat,
  libffi,
  pkgs,
  qtbase,
  toolchain,
  zlib,
}:

let
  inherit (pkgs) lib;
  autotools = cross.recipe { } cross.mkAutotoolsPackage;
  pythonVersion = lib.versions.majorMinor pkgs.python3.version;
  pythonDirectory = "python${pythonVersion}";
  targetFlags = "-arch ${toolchain.architecture} -isysroot ${toolchain.sdkRoot} -miphoneos-version-min=${toolchain.deploymentTarget}";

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

  # The modules that the bundled plugins and the krita module import.
  pyqtModules = [
    "QtCore"
    "QtGui"
    "QtWidgets"
    "QtXml"
  ];
in
rec {
  # configure accepts iOS only as a framework build, which also writes the
  # interpreter as a dynamic library. MODULE_BUILDTYPE=static puts the
  # extension modules into libpython; the libraries of the bundled HACL* and
  # mpdecimal stay separate archives, which postInstall merges into
  # libpython. pyexpat uses the expat of the application, with which the
  # bundled copy would collide. ssl is left out, because the plugin importer
  # of the iPadOS package downloads nothing.
  python = autotools "python" pkgs.python3 {
    dependencies = [
      expat
      libffi
      zlib
    ];
    configureFlags = [
      "--host=arm64-apple-ios${toolchain.deploymentTarget}"
      "--enable-framework=${placeholder "out"}"
      "--with-build-python=${pkgs.python3}/bin/${pythonDirectory}"
      "--without-ensurepip"
      "--disable-test-modules"
      "--with-system-expat"
    ];
    preConfigure = ''
      export MODULE_BUILDTYPE=static
      export IPHONEOS_DEPLOYMENT_TARGET=${toolchain.deploymentTarget}
    '';
    # The rule of the framework links libpython with $(LIBS) alone, which
    # leaves the libraries of the built-in extension modules unresolved.
    # -all_load would also load every member of those libraries, and the
    # HACL* libraries repeat their hash functions in libHacl_HMAC.
    postConfigure = ''
      substituteInPlace Makefile \
        --replace-fail '-all_load $(LIBRARY)' '-Wl,-force_load,$(LIBRARY)' \
        --replace-fail '-framework CoreFoundation $(LIBS);' '-framework CoreFoundation $(LIBS) $(MODLIBS);'
      printf 'print-modlibs:\n\t@echo $(MODLIBS)\n' > print-modlibs.mk
    '';
    preBuild = ''
      make -j"$NIX_BUILD_CORES" $(make --no-print-directory -f Makefile -f print-modlibs.mk print-modlibs \
        | tr ' ' '\n' | grep '\.a$')
    '';
    dontPatchShebangs = true;
    postInstall = ''
      ${toolchain.toolBin}/libtool -static -o "$out/lib/lib${pythonDirectory}.a" \
        lib${pythonDirectory}.a $(find Modules -name '*.a')
      mkdir -p "$out/share"
      mv "$out/lib/${pythonDirectory}" "$out/share/${pythonDirectory}"
      (
        cd "$out/share/${pythonDirectory}"
        rm -r idlelib tkinter turtledemo ensurepip config-${pythonVersion}-*
        find . -name __pycache__ -prune -exec rm -r {} +
      )
      # The headers and the dynamic library of the framework link into
      # include and lib; the static library replaces the framework.
      rm "$out/include/${pythonDirectory}" "$out/lib/lib${pythonDirectory}.dylib"
      cp -r "$out/Python.framework/Headers" "$out/include/${pythonDirectory}"
      rm -r "$out/Python.framework" "$out/bin"
    '';
  };

  # setup.py of PyQt6-sip compiles every C file of the source into the
  # PyQt6.sip module, which the executable registers as a built-in module.
  pyqt6Sip = pkgs.stdenvNoCC.mkDerivation (
    cross.platform.attributes
    // {
      pname = "pyqt6-sip-ios";
      inherit (hostPythonPackages.pyqt6-sip) version src;
      strictDeps = true;
      dontConfigure = true;
      dontStrip = true;
      buildPhase = ''
        runHook preBuild
        for source in *.c; do
          ${toolchain.toolBin}/clang ${targetFlags} -O2 -c "$source" \
            -I${python}/include/${pythonDirectory} -o "''${source%.c}.o"
        done
        ${toolchain.toolBin}/libtool -static -o libPyQt6_sip.a *.o
        runHook postBuild
      '';
      installPhase = ''
        runHook preInstall
        install -D libPyQt6_sip.a "$out/lib/libPyQt6_sip.a"
        runHook postInstall
      '';
      meta = { inherit (hostPythonPackages.pyqt6-sip.meta) license; };
    }
  );

  # sip-build generates the sources of the bindings. PyQt-builder reads the Qt
  # configuration from `qmake -query` and runs qmake on the generated .pro
  # files, which this Qt cannot build without qmake's module files, so the
  # builder records each module as JSON and skips qmake. CMake then compiles
  # the static libraries. The lists of disabled features are the output of
  # the QtCore and QtGui test programs of PyQt-builder for the Qt of
  # nix/ios/qt.nix, which the build machine cannot execute.
  pyqt6 = cross.mkCMakePackage {
    pname = "pyqt6-ios";
    inherit (hostPythonPackages.pyqt6) version src;
    dependencies = [ qtbase ];
    nativeBuildInputs = [ bindingGenerator ];
    cmakeFlags = cross.platform.qtFlags qtbase;
    patches = [ ./patches/pyqt6-process-environment-operators.patch ];

    postPatch = ''
      substituteInPlace project.py \
        --replace-fail \
          'from pyqtbuild import PyQtBindings, PyQtProject, QmakeTargetInstallable' \
          'import json
      from pyqtbuild import PyQtBindings as _PyQtBindings, PyQtProject, QmakeBuilder, QmakeTargetInstallable

      class _RecordingBuilder(QmakeBuilder):
          def _generate_module_pro_file(self, buildable, target_dir, installed):
              super()._generate_module_pro_file(buildable, target_dir, installed)
              with open(os.path.join(buildable.build_dir, "module.json"), "w") as f:
                  json.dump({
                      "target": buildable.target,
                      "directory": buildable.build_dir,
                      "sources": buildable.sources,
                      "headers": buildable.headers,
                      "include_dirs": buildable.include_dirs + [self.project.py_include_dir],
                      "define_macros": buildable.define_macros,
                  }, f)

          def _run_qmake(self, pro_name, fatal=True, recursive=False):
              return True

      class PyQtBindings(_PyQtBindings):
          _target_test_output = {
              "QtCore": ["static", "PyQt_Process"],
              "QtGui": ["PyQt_XCB", "PyQt_Wayland", "PyQt_Vulkan"],
          }

          _built_modules = (${lib.concatMapStringsSep ", " (name: ''"${name}"'') pyqtModules})

          def apply_user_defaults(self, tool):
              super().apply_user_defaults(tool)
              self.static = True

          def is_buildable(self):
              if self.name not in self._built_modules:
                  return False
              return self.handle_test_output(self._target_test_output.get(self.name, []))' \
        --replace-fail \
          "        super().__init__(sip_module='PyQt6.sip', dunder_init=True," \
          "        super().__init__(builder_factory=_RecordingBuilder, sip_module='PyQt6.sip', dunder_init=True," \
        --replace-fail \
          '        if self.license_dir is None:' \
          '        self.py_include_dir = "${python}/include/${pythonDirectory}"

              if self.license_dir is None:'
    '';

    preConfigure = ''
      sip-build \
        --verbose \
        --confirm-license \
        --no-make \
        --qmake ${qtbase}/bin/qmake \
        --build-dir generated \
        --no-tools \
        --no-designer-plugin \
        --no-qml-plugin \
        --no-dbus-python
      python3 ${./pyqt6-cmake.py} generated ${lib.concatStringsSep " " pyqtModules} > CMakeLists.txt
    '';

    # The pure Python part of PyQt6: the package file, and uic, which the
    # plugins use to load their .ui files.
    postInstall = ''
      packageDir="$out/share/${pythonDirectory}/site-packages/PyQt6"
      mkdir -p "$packageDir"
      cp ../__init__.py "$packageDir/__init__.py"
      cp -r ../uic ../lupdate "$packageDir/"
      find "$packageDir" -name __pycache__ -prune -exec rm -r {} +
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

  inherit pythonDirectory;
}
