{
  pkgs,
  versions,
  frameworkManifest,
  mkIOSKFPackage,
  libintl-ios,
}:

let
  lib = pkgs.lib;
  frameworkVersion = versions.KRITA_IOS_KF_VERSION;

  packageByName = builtins.listToAttrs (
    map (package: {
      name = package.name;
      value = package;
    }) frameworkManifest.packages
  );

  targetSpec =
    name:
    let
      package = packageByName.${name};
    in
    assert lib.assertMsg (!(package.host_only or false)) "${name} must remain an iOS target framework";
    package;

  frameworks = rec {
    kconfig-ios = mkIOSKFPackage {
      packageSpec = targetSpec "kconfig";
      sourcePackage = pkgs.kdePackages.kconfig;
      patches = [ ../../packaging/ios/frameworks/patches/kconfig-ios-no-tools.patch ];
    };

    kwidgetsaddons-ios = mkIOSKFPackage {
      packageSpec = targetSpec "kwidgetsaddons";
      sourcePackage = pkgs.kdePackages.kwidgetsaddons;
    };

    kcodecs-ios = mkIOSKFPackage {
      packageSpec = targetSpec "kcodecs";
      sourcePackage = pkgs.kdePackages.kcodecs;
    };

    kcompletion-ios = mkIOSKFPackage {
      packageSpec = targetSpec "kcompletion";
      sourcePackage = pkgs.kdePackages.kcompletion;
      frameworkDependencies = [
        kcodecs-ios
        kconfig-ios
        kwidgetsaddons-ios
      ];
    };

    kcoreaddons-ios = mkIOSKFPackage {
      packageSpec = targetSpec "kcoreaddons";
      sourcePackage = pkgs.kdePackages.kcoreaddons;
    };

    kguiaddons-ios = mkIOSKFPackage {
      packageSpec = targetSpec "kguiaddons";
      sourcePackage = pkgs.kdePackages.kguiaddons;
    };

    ki18n-ios = mkIOSKFPackage {
      packageSpec = targetSpec "ki18n";
      sourcePackage = pkgs.kdePackages.ki18n;
      targetPackageDependencies = [ libintl-ios ];
    };

    kitemviews-ios = mkIOSKFPackage {
      packageSpec = targetSpec "kitemviews";
      sourcePackage = pkgs.kdePackages.kitemviews;
    };

    kcolorscheme-ios = mkIOSKFPackage {
      packageSpec = targetSpec "kcolorscheme";
      sourcePackage = pkgs.kdePackages.kcolorscheme;
      frameworkDependencies = [
        kconfig-ios
        kguiaddons-ios
        ki18n-ios
      ];
    };
  };
in
assert lib.assertMsg (frameworkManifest.schema == 1) "unsupported iOS KF6 manifest schema";
assert lib.assertMsg (
  frameworkManifest.frameworks_version == frameworkVersion
) "iOS KF6 manifest version does not match versions.env";
assert lib.assertMsg (
  frameworkManifest.target_defaults.qt_version == versions.KRITA_IOS_QT_VERSION
) "iOS KF6 manifest Qt version does not match versions.env";
assert lib.assertMsg (lib.all (package: package.version == frameworkVersion)
  frameworkManifest.packages
) "every iOS KF6 manifest package must use the pinned Frameworks version";
frameworks
