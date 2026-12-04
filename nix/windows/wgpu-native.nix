# SPDX-License-Identifier: GPL-3.0-or-later
#
# wgpu-native for the Windows canvas (KisWgpuCanvas). The nixpkgs set is the
# one nix/windows/default.nix already evaluates. The cross package is the same
# derivation as scripts/perf/wgpu-embed/wgpu-native-windows.nix, so the header
# API the product uses matches the one the test application was built with.
{ pkgs }:
pkgs.pkgsCross.mingwW64.wgpu-native
