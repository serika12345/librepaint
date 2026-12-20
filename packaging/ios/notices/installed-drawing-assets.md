<!--
SPDX-FileCopyrightText: 2026 LibrePaint contributors
SPDX-License-Identifier: CC0-1.0
-->

# Installed drawing assets

This notice covers the brushes, patterns, gradients, palettes, presets,
templates, symbols, icons, gamut masks, scripts, workspaces, three ICC profiles,
and line markers installed by the LibrePaint iOS build. `installed-asset-licenses.json` maps
every file to its license. The files are unmodified.

## Creative Commons and public domain assets

- David Revoy, Ramon Miranda, Timothée Giet and others created the patterns,
  the gradients, two presets and one brush tip. They are byte-identical to the
  entries of the Krita 3 and Krita 4 resource bundles, which declare CC-0.
- David Gowers created the 31 dither patterns, CC-BY-SA-4.0.
  https://www.gnome-look.org/p/1106497/
- David Revoy and Ramon Miranda created the palettes, CC-BY-3.0. Individual
  palettes name further authors and permissions in their comments.
- Ramon Miranda created the RGBA brushes, CC-BY-3.0.
- Wolthera van Hövell and David Revoy created the SeExpr example bundle,
  CC-BY-SA-4.0. The bundle names CC-BY-SA; the KDE licensing policy of its
  publication date fixes the version.
  https://krita-artists.org/t/procedural-texture-generator-example-and-wishes/7638
- Martin Owens and Tavmjong Bah created the word balloons, public domain.
- David Revoy created the Pepper&Carrot speech bubbles, CC-BY-SA-3.0;
  Wolthera van Hövell tot Westerflier converted them.
  https://www.peppercarrot.com/
- Wolthera van Hövell tot Westerflier and the Krita Foundation created the
  brush preset icon symbols, CC0-1.0.
- Timothée Giet created the template icons, CC-BY-SA-4.0.

## ICC profiles

- `cmyk.icm`: created by Graeme W. Gill, released into the public domain.
- `scRGB.icm`: 2009 - Cyrille Berger, free for use and redistribution.
- `krita25_lcms-builtin-sRGB_g100-truegamma.icc`: contributed by Elle Stone, GPL;
  its copyright tag reads "No copyright, use freely".
- One layer of the English animation template embeds the sRGB profile of the
  Hewlett-Packard Company, unchanged, under `LicenseRef-HP-sRGB.txt`.

The general remark in the profile README dates from 2004. It describes earlier
files that upstream replaced or removed in October 2014.

## SeExpr example

`Disney_noisecolor2.kse` contains an example of the SeExpr distribution.
Copyright Disney Enterprises, Inc. All rights reserved. It is licensed under
the Apache License, Version 2.0, with section 6 replaced by:

> 6. Trademarks. This License does not grant permission to use the trade names,
> trademarks, service marks, or product names of the Licensor and its
> affiliates, except as required for reproducing the content of the NOTICE file.

## Krita project-wide GPL

The remaining files have no license notice of their own and are distributed
under Krita's project-wide GPL version 3 declaration. The upstream history
names these contributors:

- watercolor presets: Ramon Miranda;
- brush preset icons: Wolthera van Hövell tot Westerflier, David Revoy, Scott
  Petrovic and Ramon Miranda;
- gamut masks: Anna Medonosova;
- animation template: Saisho Kazuki; comic templates: Timothée Giet, Boudewijn
  Rempt and Jun Shiozawa; design templates: David Revoy and pomke; DSLR and
  texture templates: Simon Legrand and mifth;
- animation palette: Eoin O'Neill; preset tags: Boudewijn Rempt;
- line markers: the Inkscape authors, adapted by Dmitry Kazakov;
- workspaces: Sven Langkamp, Timothée Giet and Eoin O'Neill.

https://krita.org/en/about/license/
