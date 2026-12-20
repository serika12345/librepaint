install( FILES 
light_template_animation.png
dark_template_animation.png
DESTINATION
${KDE_INSTALL_DATADIR}/krita/pics
)

set(librepaint_ANIMATION_TEMPLATES Anim-Jp-JP)
if(NOT IOS)
    # One layer embeds the Hewlett-Packard sRGB profile, which has no license
    # record in the iOS asset manifest.
    list(APPEND librepaint_ANIMATION_TEMPLATES Anim-Jp-EN)
endif()
list(TRANSFORM librepaint_ANIMATION_TEMPLATES APPEND .kra OUTPUT_VARIABLE librepaint_ANIMATION_TEMPLATE_FILES)
list(TRANSFORM librepaint_ANIMATION_TEMPLATES APPEND .desktop OUTPUT_VARIABLE librepaint_ANIMATION_TEMPLATE_ENTRIES)

install( FILES
    ${librepaint_ANIMATION_TEMPLATE_FILES}
DESTINATION ${KDE_INSTALL_DATADIR}/krita/templates/animation/.source)

install( FILES
    .directory
    ${librepaint_ANIMATION_TEMPLATE_ENTRIES}
DESTINATION ${KDE_INSTALL_DATADIR}/krita/templates/animation)
