# The Xcode installation and the target values of packaging/ios/versions.env.
# The path of the SDK carries its version, so a build stops when the installed
# Xcode provides another SDK.
{ versions }:

rec {
  xcodeApp = "/Applications/Xcode.app";
  developerDir = "${xcodeApp}/Contents/Developer";
  toolBin = "${developerDir}/Toolchains/XcodeDefault.xctoolchain/usr/bin";
  sdkVersion = versions.KRITA_IOS_SDK_VERSION;
  sdkRoot = "${developerDir}/Platforms/iPhoneOS.platform/Developer/SDKs/iPhoneOS${sdkVersion}.sdk";
  architecture = versions.KRITA_IOS_ARCHITECTURE;
  deploymentTarget = versions.KRITA_IOS_DEPLOYMENT_TARGET;
}
