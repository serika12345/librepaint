#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the Xcode project of PenReference, the pen display reference app.

Usage: genproj.py PROJECT_DIR DEVELOPMENT_TEAM
  PROJECT_DIR must contain App/ (App.swift and Info.plist) and receives
  PenReference.xcodeproj. The team signs the target with automatic signing.
"""
import itertools
import os
import sys

c = itertools.count(1)
def i(): return "A0%022X" % next(c)
ids = {k: i() for k in """proj main grpApp grpProducts appSwift appPlist appRef
appBF appTarget appSrcPhase appFwPhase appResPhase appCfgList appDbg appRel
projCfgList projDbg projRel""".split()}
d = ids
team = sys.argv[2]
common = ('SDKROOT = iphoneos; IPHONEOS_DEPLOYMENT_TARGET = 17.0; TARGETED_DEVICE_FAMILY = 2; '
          'CODE_SIGN_STYLE = Automatic; DEVELOPMENT_TEAM = %s; SWIFT_VERSION = 5.0; '
          'CLANG_ENABLE_OBJC_ARC = YES; ONLY_ACTIVE_ARCH = YES; ARCHS = arm64; '
          'ENABLE_USER_SCRIPT_SANDBOXING = NO;' % team)
def cfg(identifier, name, extra):
    return ('%s = {isa = XCBuildConfiguration; buildSettings = {%s %s}; name = %s; };'
            % (identifier, common, extra, name))
appS = ('PRODUCT_NAME = PenReference; PRODUCT_BUNDLE_IDENTIFIER = local.librepaint.penref; '
        'INFOPLIST_FILE = App/Info.plist; GENERATE_INFOPLIST_FILE = NO;')
out = f"""// !$*UTF8*$!
{{ archiveVersion = 1; classes = {{}}; objectVersion = 56; objects = {{
{d['appSwift']} = {{isa = PBXFileReference; lastKnownFileType = sourcecode.swift; path = App.swift; sourceTree = "<group>"; }};
{d['appPlist']} = {{isa = PBXFileReference; lastKnownFileType = text.plist.xml; path = Info.plist; sourceTree = "<group>"; }};
{d['appRef']} = {{isa = PBXFileReference; explicitFileType = wrapper.application; includeInIndex = 0; path = PenReference.app; sourceTree = BUILT_PRODUCTS_DIR; }};
{d['appBF']} = {{isa = PBXBuildFile; fileRef = {d['appSwift']}; }};
{d['main']} = {{isa = PBXGroup; children = ({d['grpApp']}, {d['grpProducts']}); sourceTree = "<group>"; }};
{d['grpApp']} = {{isa = PBXGroup; children = ({d['appSwift']}, {d['appPlist']}); path = App; sourceTree = "<group>"; }};
{d['grpProducts']} = {{isa = PBXGroup; children = ({d['appRef']}); name = Products; sourceTree = "<group>"; }};
{d['appSrcPhase']} = {{isa = PBXSourcesBuildPhase; files = ({d['appBF']}); }};
{d['appFwPhase']} = {{isa = PBXFrameworksBuildPhase; files = (); }};
{d['appResPhase']} = {{isa = PBXResourcesBuildPhase; files = (); }};
{d['appTarget']} = {{isa = PBXNativeTarget; buildConfigurationList = {d['appCfgList']}; buildPhases = ({d['appSrcPhase']}, {d['appFwPhase']}, {d['appResPhase']}); dependencies = (); name = PenReference; productName = PenReference; productReference = {d['appRef']}; productType = "com.apple.product-type.application"; }};
{d['proj']} = {{isa = PBXProject; attributes = {{LastUpgradeCheck = 2600; }}; buildConfigurationList = {d['projCfgList']}; compatibilityVersion = "Xcode 14.0"; developmentRegion = en; knownRegions = (en, Base); mainGroup = {d['main']}; productRefGroup = {d['grpProducts']}; projectDirPath = ""; projectRoot = ""; targets = ({d['appTarget']}); }};
{cfg(d['appDbg'], 'Debug', appS)}
{cfg(d['appRel'], 'Release', appS)}
{cfg(d['projDbg'], 'Debug', 'DEBUG_INFORMATION_FORMAT = dwarf;')}
{cfg(d['projRel'], 'Release', '')}
{d['appCfgList']} = {{isa = XCConfigurationList; buildConfigurations = ({d['appDbg']}, {d['appRel']}); defaultConfigurationName = Debug; }};
{d['projCfgList']} = {{isa = XCConfigurationList; buildConfigurations = ({d['projDbg']}, {d['projRel']}); defaultConfigurationName = Debug; }};
}}; rootObject = {d['proj']}; }}
"""
project = os.path.join(sys.argv[1], "PenReference.xcodeproj")
os.makedirs(os.path.join(project, "xcshareddata", "xcschemes"), exist_ok=True)
with open(os.path.join(project, "project.pbxproj"), "w") as handle:
    handle.write(out)

scheme = f"""<?xml version="1.0" encoding="UTF-8"?>
<Scheme LastUpgradeVersion = "2600" version = "1.7">
  <BuildAction parallelizeBuildables = "YES" buildImplicitDependencies = "YES">
    <BuildActionEntries>
      <BuildActionEntry buildForTesting = "YES" buildForRunning = "YES" buildForProfiling = "NO" buildForArchiving = "NO" buildForAnalyzing = "NO">
        <BuildableReference BuildableIdentifier = "primary" BlueprintIdentifier = "{d['appTarget']}" BuildableName = "PenReference.app" BlueprintName = "PenReference" ReferencedContainer = "container:PenReference.xcodeproj"/>
      </BuildActionEntry>
    </BuildActionEntries>
  </BuildAction>
  <LaunchAction buildConfiguration = "Debug" selectedDebuggerIdentifier = "" selectedLauncherIdentifier = "Xcode.IDEFoundation.Launcher.PosixSpawn" launchStyle = "0" useCustomWorkingDirectory = "NO" ignoresPersistentStateOnLaunch = "NO" debugDocumentVersioning = "YES" allowLocationSimulation = "YES">
    <BuildableProductRunnable runnableDebuggingMode = "0">
      <BuildableReference BuildableIdentifier = "primary" BlueprintIdentifier = "{d['appTarget']}" BuildableName = "PenReference.app" BlueprintName = "PenReference" ReferencedContainer = "container:PenReference.xcodeproj"/>
    </BuildableProductRunnable>
  </LaunchAction>
</Scheme>
"""
with open(os.path.join(project, "xcshareddata", "xcschemes", "PenReference.xcscheme"), "w") as handle:
    handle.write(scheme)
