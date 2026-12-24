{
  mkIOSMesonPackage,
  packageSpec,
  pystring,
}:

mkIOSMesonPackage {
  pname = "pystring-ios";
  inherit (packageSpec) version;
  src = pystring.src;
  mesonFlags = packageSpec.meson_args;

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  staticArchives = packageSpec.artifacts;

  meta = {
    description = "Static pystring cross-compiled for the Krita iPadOS target";
    inherit (pystring.meta) license;
  };
}
