"""The toolbox section of each tool decides whether one finger reaches it
after the first pen input of a session (KisInputConfig::toolDrawsWithTouch):
the Shape, Fill and Select sections draw and keep fingers out, the other
sections take one finger. An upstream change of a section, or a new tool,
changes that silently, so this table fixes the section of every tool."""

import pathlib
import re
import subprocess
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]

DRAWING_SECTIONS = {"Shape", "Fill", "Select"}

# The calligraphy tool draws vector strokes from the Main section, so
# KisInputConfig::toolDrawsWithTouch() names it.
CALLIGRAPHY_FACTORY = "plugins/tools/karbonplugins/tools/CalligraphyTool/KarbonCalligraphyToolFactory.cpp"

EXPECTED_SECTIONS = {
    "libs/flake/tools/KoPathToolFactory.cpp": "Main",
    "libs/flake/tools/KoZoomToolFactory.cpp": "Navigation",
    "plugins/assistants/Assistants/kis_assistant_tool.h": "View",
    "plugins/tools/basictools/kis_tool_brush.h": "Shape",
    "plugins/tools/basictools/kis_tool_colorsampler.h": "Fill",
    "plugins/tools/basictools/kis_tool_ellipse.h": "Shape",
    "plugins/tools/basictools/kis_tool_fill.h": "Fill",
    "plugins/tools/basictools/kis_tool_gradient.h": "Fill",
    "plugins/tools/basictools/kis_tool_line.h": "Shape",
    "plugins/tools/basictools/kis_tool_measure.h": "View",
    "plugins/tools/basictools/kis_tool_move.h": "Transform",
    "plugins/tools/basictools/kis_tool_multihand.h": "Shape",
    "plugins/tools/basictools/kis_tool_pan.cpp": "Navigation",
    "plugins/tools/basictools/kis_tool_path.h": "Shape",
    "plugins/tools/basictools/kis_tool_pencil.h": "Shape",
    "plugins/tools/basictools/kis_tool_rectangle.h": "Shape",
    "plugins/tools/defaulttool/defaulttool/DefaultToolFactory.cpp": "Main",
    "plugins/tools/defaulttool/referenceimagestool/ToolReferenceImages.h": "View",
    CALLIGRAPHY_FACTORY: "Main",
    "plugins/tools/selectiontools/KisToolSelectMagnetic.h": "Select",
    "plugins/tools/selectiontools/kis_tool_select_contiguous.h": "Select",
    "plugins/tools/selectiontools/kis_tool_select_elliptical.h": "Select",
    "plugins/tools/selectiontools/kis_tool_select_outline.h": "Select",
    "plugins/tools/selectiontools/kis_tool_select_path.h": "Select",
    "plugins/tools/selectiontools/kis_tool_select_polygonal.h": "Select",
    "plugins/tools/selectiontools/kis_tool_select_rectangular.h": "Select",
    "plugins/tools/selectiontools/kis_tool_select_similar.h": "Select",
    "plugins/tools/svgtexttool/SvgTextToolFactory.cpp": "Main",
    "plugins/tools/tool_crop/kis_tool_crop.h": "Transform",
    "plugins/tools/tool_dyna/kis_tool_dyna.h": "Shape",
    "plugins/tools/tool_enclose_and_fill/KisToolEncloseAndFillFactory.h": "Fill",
    "plugins/tools/tool_knife/KisToolKnife.h": "Main",
    "plugins/tools/tool_lazybrush/kis_tool_lazy_brush.h": "Fill",
    "plugins/tools/tool_polygon/kis_tool_polygon.h": "Shape",
    "plugins/tools/tool_polyline/kis_tool_polyline.h": "Shape",
    "plugins/tools/tool_smart_patch/kis_tool_smart_patch.h": "Fill",
    "plugins/tools/tool_transform2/kis_tool_transform.h": "Transform",
}


def declared_sections():
    output = subprocess.run(
        ["git", "grep", "-n", "setSection(ToolBoxSection::", "--", "libs", "plugins"],
        cwd=ROOT, check=True, capture_output=True, text=True).stdout
    sections = {}
    for line in output.splitlines():
        path = line.split(":", 1)[0]
        if "/tests/" in path:
            continue
        match = re.search(r"setSection\(ToolBoxSection::(\w+)\)", line)
        if match:
            sections[path] = match.group(1)
    return sections


class TouchToolSectionsTest(unittest.TestCase):
    def test_every_tool_keeps_its_touch_section(self):
        self.assertEqual(declared_sections(), EXPECTED_SECTIONS)

    def test_the_calligraphy_exception_names_the_factory_id(self):
        factory = (ROOT / CALLIGRAPHY_FACTORY).read_text()
        self.assertIn('KoToolFactoryBase("KarbonCalligraphyTool")', factory)
        config = (ROOT / "libs/input/ui/kis_input_config.cpp").read_text()
        self.assertIn('QLatin1String("KarbonCalligraphyTool")', config)
        for section in DRAWING_SECTIONS:
            self.assertIn(f"ToolBoxSection::{section}", config)


if __name__ == "__main__":
    unittest.main()
