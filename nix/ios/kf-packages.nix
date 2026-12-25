{
  pkgs,
  frameworkManifest,
  mkIOSKFPackage,
  libintl-ios,
}:

let
  lib = pkgs.lib;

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
      patches = [ ../../packaging/ios/frameworks/patches/kwidgetsaddons-ios-no-kcharselect-data.patch ];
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
      # The static libintl calls iconv from the SDK, as its intl.pc records.
      # KF6I18n exports the libraries given here as its link interface.
      extraCmakeFlags = [ "-DLibIntl_LIBRARIES:STRING=${libintl-ios}/lib/libintl.a;iconv" ];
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
frameworks
