# Derived from KritaShellExtension v1.2.4d (MIT, Copyright (c) 2016-2022
# Alvin Wong). LibrePaint changes: every registry name moves from Krita to
# ${LIBREPAINT_APPNAME}, an extension keeps the default program it already
# has, and the uninstaller removes only the values this installer wrote.
!macro RefreshShell_Macro
	# SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr)
	#   SHCNE_ASSOCCHANGED 0x08000000
	#   SHCNF_IDLIST 0
	System::Call "shell32.dll::SHChangeNotify(i 0x08000000, i 0, i 0, i 0)"
!macroend
!define RefreshShell '!insertmacro RefreshShell_Macro'

# Shell extension constants
!define /ifndef KRITASHELLEX_DLL_SOURCE_DIR ""
!define KRITASHELLEX_VERSION "1.2.4.4"
!getdllversion "${KRITASHELLEX_DLL_SOURCE_DIR}kritashellex32.dll" KRITASHELLEX_DLLVER_32_
!define KRITASHELLEX_DLLVER_32 "${KRITASHELLEX_DLLVER_32_1}.${KRITASHELLEX_DLLVER_32_2}.${KRITASHELLEX_DLLVER_32_3}.${KRITASHELLEX_DLLVER_32_4}"
!getdllversion "${KRITASHELLEX_DLL_SOURCE_DIR}kritashellex64.dll" KRITASHELLEX_DLLVER_64_
!define KRITASHELLEX_DLLVER_64 "${KRITASHELLEX_DLLVER_64_1}.${KRITASHELLEX_DLLVER_64_2}.${KRITASHELLEX_DLLVER_64_3}.${KRITASHELLEX_DLLVER_64_4}"
!if ${KRITASHELLEX_DLLVER_32} != ${KRITASHELLEX_DLLVER_64}
	!error "kritashellex32.dll (${KRITASHELLEX_DLLVER_32}) and kritashellex64.dll (${KRITASHELLEX_DLLVER_64}) version mismatch. ${KRITASHELLEX_VERSION} is expected."
!endif
!if ${KRITASHELLEX_VERSION} == "1.2.4.3"
	# HACK: in v1.2.4c we reuse the old built DLLs
	!if "1.2.4.2" != ${KRITASHELLEX_DLLVER_32}
		!error "Krita shell extension version 1.2.4.2 expected, got ${KRITASHELLEX_DLLVER_32} instead."
	!endif
!else if ${KRITASHELLEX_VERSION} == "1.2.4.4"
	# HACK: in v1.2.4d we reuse the old built DLLs
	!if "1.2.4.2" != ${KRITASHELLEX_DLLVER_32}
		!error "Krita shell extension version 1.2.4.2 expected, got ${KRITASHELLEX_DLLVER_32} instead."
	!endif
!else
	!if ${KRITASHELLEX_VERSION} != ${KRITASHELLEX_DLLVER_32}
		!error "Krita shell extension version ${KRITASHELLEX_VERSION} expected, got ${KRITASHELLEX_DLLVER_32} instead."
	!endif
!endif

!define /ifndef KRITA_SHELLEX_DIR "$INSTDIR"

# CLSIDs of the shell extension classes
!define KRITASHELLEX_CLSID_THUMBNAILPROVIDER "{C6806289-D605-4AFE-A778-BC584303DB9A}"
!define KRITASHELLEX_CLSID_PROPERTYHANDLER "{C8E5509D-6F68-480C-8A41-DB64AECE94C6}"
# LibrePaint's thumbnail provider for .procreate, a 64-bit DLL only.
!define LIBREPAINT_CLSID_PROCREATETHUMBNAIL "{C5328C2E-C31D-494F-AD54-DD66DBA207EC}"
!define LIBREPAINT_PROCREATETHUMBNAIL_DLL "librepaint-procreate-thumbnail64.dll"

!macro ForEachGenericImage_Macro _var
	!ifdef ForEachGenericImage_inBlock
		!error "Previous ForEachGenericImage not closed"
	!endif
	!define ForEachGenericImage_inBlock
	Push ""
	Push ".jpg"
	Push ".jpeg"
	Push ".png"
	Push ".gif"
	Push ".tif"
	Push ".tiff"
	Push ".psd"
	Push ".xcf"
	Push ".exr"
	Push ".bmp"
	Push ".webp"
	Push ".heif"
	Push ".heic"
	Push ".avif"
	Push ".jxl"
	${Do}
		Pop "${_var}"
		${If} "${_var}" == ""
			${Break}
		${EndIf}
!macroend
!define ForEachGenericImage "!insertmacro ForEachGenericImage_Macro"

!macro EndForEachGenericImage_Macro
	!ifndef ForEachGenericImage_inBlock
		!error "EndForEachGenericImage when not in block"
	!endif
	${Loop}
	!undef ForEachGenericImage_inBlock
	!define /redef /math ForEachGenericImage_counter "${ForEachGenericImage_inBlock}" + 1
!macroend
!define EndForEachGenericImage "!insertmacro EndForEachGenericImage_Macro"

!macro Krita_RegisterComComonents_Macro Bits
	SetRegView ${Bits}
	File "/oname=${KRITA_SHELLEX_DIR}\kritashellex${Bits}.dll" "${KRITASHELLEX_DLL_SOURCE_DIR}kritashellex${Bits}.dll"
	File /nonfatal "/oname=${KRITA_SHELLEX_DIR}\kritashellex${Bits}.pdb" "${KRITASHELLEX_DLL_SOURCE_DIR}kritashellex${Bits}.pdb"
	# Register Thumbnail Provider
	WriteRegStr HKCR "CLSID\${KRITASHELLEX_CLSID_THUMBNAILPROVIDER}" \
	                 "" "Krita Thumbnail Provider"
	WriteRegStr HKCR "CLSID\${KRITASHELLEX_CLSID_THUMBNAILPROVIDER}\InprocServer32" \
	                 "" "${KRITA_SHELLEX_DIR}\kritashellex${Bits}.dll"
	WriteRegStr HKCR "CLSID\${KRITASHELLEX_CLSID_THUMBNAILPROVIDER}\InprocServer32" \
	                 "ThreadingModel" "Apartment"
	# Register Property Handler
	WriteRegStr HKCR "CLSID\${KRITASHELLEX_CLSID_PROPERTYHANDLER}" \
	                 "" "Krita Property Handler"
	WriteRegStr HKCR "CLSID\${KRITASHELLEX_CLSID_PROPERTYHANDLER}\InprocServer32" \
	                 "" "${KRITA_SHELLEX_DIR}\kritashellex${Bits}.dll"
	WriteRegStr HKCR "CLSID\${KRITASHELLEX_CLSID_PROPERTYHANDLER}\InprocServer32" \
	                 "ThreadingModel" "Apartment"
	WriteRegStr HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.kra" \
	                 "" "${KRITASHELLEX_CLSID_PROPERTYHANDLER}"
	WriteRegStr HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.krz" \
	                 "" "${KRITASHELLEX_CLSID_PROPERTYHANDLER}"
	WriteRegStr HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.ora" \
	                 "" "${KRITASHELLEX_CLSID_PROPERTYHANDLER}"
	SetRegView lastused
!macroend
!define Krita_RegisterComComonents '!insertmacro Krita_RegisterComComonents_Macro'

!macro Krita_UnregisterComComonents_Macro Bits
	SetRegView ${Bits}
	DeleteRegKey HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.kra"
	DeleteRegKey HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.krz"
	DeleteRegKey HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.ora"
	DeleteRegKey HKCR "CLSID\${KRITASHELLEX_CLSID_THUMBNAILPROVIDER}"
	DeleteRegKey HKCR "CLSID\${KRITASHELLEX_CLSID_PROPERTYHANDLER}"
	${RefreshShell}
	Sleep 200
	Delete ${KRITA_SHELLEX_DIR}\kritashellex${Bits}.pdb
	# Try deleting, rename if failed
	ClearErrors
	Delete ${KRITA_SHELLEX_DIR}\kritashellex${Bits}.dll
	${If} ${Errors}
		push $R0
		GetTempFileName $R0 ${KRITA_SHELLEX_DIR}
		SetDetailsPrint none
		Delete $R0
		SetDetailsPrint lastused
		ClearErrors
		Rename ${KRITA_SHELLEX_DIR}\kritashellex${Bits}.dll $R0
		${If} ${Errors}
			Delete /REBOOTOK ${KRITA_SHELLEX_DIR}\kritashellex${Bits}.dll
		${Else}
			Delete /REBOOTOK $R0
		${EndIf}
		pop $R0
	${EndIf}
	SetRegView lastused
!macroend
!define Krita_UnregisterComComonents '!insertmacro Krita_UnregisterComComonents_Macro'

!macro LibrePaint_ClaimExtension_Macro Ext ProgId ContentType
	Push $R9
	ReadRegStr $R9 HKCR "${Ext}" ""
	${If} $R9 == ""
	${OrIf} $R9 == "${ProgId}"
		WriteRegStr HKCR "${Ext}" "" "${ProgId}"
		WriteRegStr HKCR "${Ext}" "Content Type" "${ContentType}"
	${EndIf}
	Pop $R9
!macroend
!define LibrePaint_ClaimExtension '!insertmacro LibrePaint_ClaimExtension_Macro'

!macro LibrePaint_ReleaseExtension_Macro Ext ProgId
	Push $R9
	ReadRegStr $R9 HKCR "${Ext}" ""
	${If} $R9 == "${ProgId}"
		DeleteRegValue HKCR "${Ext}" ""
		DeleteRegValue HKCR "${Ext}" "Content Type"
	${EndIf}
	DeleteRegValue HKCR "${Ext}\OpenWithProgIds" "${ProgId}"
	Pop $R9
!macroend
!define LibrePaint_ReleaseExtension '!insertmacro LibrePaint_ReleaseExtension_Macro'

!macro Krita_RegisterFileAssociation_Macro KritaExePath
	File "/oname=${KRITA_SHELLEX_DIR}\kritafile.ico" kritafile.ico
	File "/oname=${KRITA_SHELLEX_DIR}\krita.ico" krita.ico
	# Remove existing associations (really though?)
	#DeleteRegKey HKCR ".kra"
	#DeleteRegKey HKCR ".krz"
	#DeleteRegKey HKCR ".ora"
	#DeleteRegKey HKCR "${LIBREPAINT_PROGID}.Document"
	#DeleteRegKey HKCR "${LIBREPAINT_PROGID}.ArchiveDocument"
	#DeleteRegKey HKCR "${LIBREPAINT_PROGID}.OpenRaster"
	# Register .kra
	${LibrePaint_ClaimExtension} ".kra" "${LIBREPAINT_PROGID}.Document" "application/x-krita"
	# Register .krz
	${LibrePaint_ClaimExtension} ".krz" "${LIBREPAINT_PROGID}.ArchiveDocument" "application/x-krita-archive"
	# Register .ora
	${LibrePaint_ClaimExtension} ".ora" "${LIBREPAINT_PROGID}.OpenRaster" "image/openraster"
	# Register ProgId
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.Document" \
	                 "" "Krita Image Document"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.Document" \
	                 "FriendlyTypeName" "Krita Image Document"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.Document\DefaultIcon" \
	                 "" "$\"${KRITA_SHELLEX_DIR}\kritafile.ico$\",0"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" \
	                 "" "Krita Archive Image Document"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" \
	                 "FriendlyTypeName" "Krita Archive Image Document"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.ArchiveDocument\DefaultIcon" \
	                 "" "$\"${KRITA_SHELLEX_DIR}\kritafile.ico$\",0"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.OpenRaster" \
	                 "" "OpenRaster Image Document"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.OpenRaster" \
	                 "FriendlyTypeName" "OpenRaster Image Document"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.OpenRaster\DefaultIcon" \
	                 "" "$\"${KRITA_SHELLEX_DIR}\kritafile.ico$\",0"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.PaintopPreset" \
	                 "" "Krita Brush Preset File"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.PaintopPreset" \
	                 "FriendlyTypeName" "Krita Brush Preset File"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.PaintopPreset\DefaultIcon" \
	                 "" "$\"${KRITA_SHELLEX_DIR}\kritafile.ico$\",0"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.GenericImage" \
	                 "" "Image File"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.GenericImage" \
	                 "FriendlyTypeName" "Image File"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.GenericImage\DefaultIcon" \
	                 "" "$\"${KRITA_SHELLEX_DIR}\kritafile.ico$\",0"
	# Set Thumbnail Overlay
	# Do this even if not installing thumbnail handler, since thumbnails
	# will show as long as they exist in the thumbnail cache, and if the
	# associated open command has no icon resources it will show an ugly
	# "unknown filetype" icon.
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.Document" \
	                 "TypeOverlay" "$\"${KRITA_SHELLEX_DIR}\krita.ico$\",0"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" \
	                 "TypeOverlay" "$\"${KRITA_SHELLEX_DIR}\krita.ico$\",0"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.OpenRaster" \
	                 "TypeOverlay" "$\"${KRITA_SHELLEX_DIR}\krita.ico$\",0"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.PaintopPreset" \
	                 "TypeOverlay" "$\"${KRITA_SHELLEX_DIR}\krita.ico$\",0"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.GenericImage" \
	                 "TypeOverlay" "$\"${KRITA_SHELLEX_DIR}\krita.ico$\",0"
	${If} ${KritaExePath} != ""
		# Open Command
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.Document\shell\open\command" \
						 "" "$\"${KritaExePath}$\" $\"%1$\""
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.Document\shell\open" \
						 "FriendlyAppName" "${LIBREPAINT_APPNAME}"
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.ArchiveDocument\shell\open\command" \
						 "" "$\"${KritaExePath}$\" $\"%1$\""
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.ArchiveDocument\shell\open" \
						 "FriendlyAppName" "${LIBREPAINT_APPNAME}"
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.OpenRaster\shell\open\command" \
						 "" "$\"${KritaExePath}$\" $\"%1$\""
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.OpenRaster\shell\open" \
						 "FriendlyAppName" "${LIBREPAINT_APPNAME}"
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.PaintopPreset\shell\open\command" \
						 "" "$\"${KritaExePath}$\" $\"%1$\""
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.PaintopPreset\shell\open" \
						 "FriendlyAppName" "${LIBREPAINT_APPNAME}"
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.GenericImage\shell\open\command" \
						 "" "$\"${KritaExePath}$\" $\"%1$\""
		WriteRegStr HKCR "${LIBREPAINT_PROGID}.GenericImage\shell\open" \
						 "FriendlyAppName" "${LIBREPAINT_APPNAME}"
		#Register OpenWithProgIds
		WriteRegStr HKCR ".kra\OpenWithProgIds" \
						 "${LIBREPAINT_PROGID}.Document" ""
		WriteRegStr HKCR ".krz\OpenWithProgIds" \
						 "${LIBREPAINT_PROGID}.ArchiveDocument" ""
		WriteRegStr HKCR ".ora\OpenWithProgIds" \
						 "${LIBREPAINT_PROGID}.OpenRaster" ""
		WriteRegStr HKCR ".kpp\OpenWithProgIds" \
						 "${LIBREPAINT_PROGID}.PaintopPreset" ""
		Push $0
		${ForEachGenericImage} $0
			WriteRegStr HKCR "$0\OpenWithProgIds" \
							 "${LIBREPAINT_PROGID}.GenericImage" ""
		${EndForEachGenericImage}
		Pop $0
		# Default Program (Vista+)
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities" \
		                 "ApplicationDescription" "The free sketching and painting program."
		#WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities" \
		#                 "ApplicationIcon" "$\"${KRITA_SHELLEX_DIR}\krita.ico$\",0"
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities" \
		                 "ApplicationName" "${LIBREPAINT_APPNAME}"
		#WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\DefaultIcon" \
		#                 "" "$\"${KRITA_SHELLEX_DIR}\krita.ico$\",0"
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\FileAssociations" \
		                 ".kra" "${LIBREPAINT_PROGID}.Document"
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\FileAssociations" \
		                 ".krz" "${LIBREPAINT_PROGID}.ArchiveDocument"
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\FileAssociations" \
		                 ".ora" "${LIBREPAINT_PROGID}.OpenRaster"
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\MIMEAssociations" \
		                 "application/x-krita" "${LIBREPAINT_PROGID}.Document"
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\MIMEAssociations" \
		                 "application/x-krita-archive" "${LIBREPAINT_PROGID}.ArchiveDocument"
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\MIMEAssociations" \
		                 "image/openraster" "${LIBREPAINT_PROGID}.OpenRaster"
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\FileAssociations" \
		                 ".kpp" "${LIBREPAINT_PROGID}.PaintopPreset"
		Push $0
		${ForEachGenericImage} $0
			WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\FileAssociations" \
			                 "$0" "${LIBREPAINT_PROGID}.GenericImage"
		${EndForEachGenericImage}
		Pop $0
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\shell\open\command" \
						 "" "$\"${KritaExePath}$\" $\"%1$\""
		WriteRegStr HKLM "${LIBREPAINT_REGROOT}\Capabilities\shell\open" \
						 "FriendlyAppName" "${LIBREPAINT_APPNAME}"
		WriteRegStr HKLM "Software\RegisteredApplications" \
						 "${LIBREPAINT_APPNAME}" "${LIBREPAINT_REGROOT}\Capabilities"
		# Registration registry keys
		# This `FriendlyAppName` value is documented but doesn't seem to be used
		WriteRegStr HKCR "Applications\LibrePaint.exe" \
						 "FriendlyAppName" "${LIBREPAINT_APPNAME}"
		WriteRegStr HKCR "Applications\LibrePaint.exe\SupportedTypes" \
						 ".kra" ""
		WriteRegStr HKCR "Applications\LibrePaint.exe\SupportedTypes" \
						 ".krz" ""
		WriteRegStr HKCR "Applications\LibrePaint.exe\SupportedTypes" \
						 ".ora" ""
		WriteRegStr HKCR "Applications\LibrePaint.exe\SupportedTypes" \
						 ".kpp" ""
		Push $0
		${ForEachGenericImage} $0
			WriteRegStr HKCR "Applications\LibrePaint.exe\SupportedTypes" \
							 "$0" ""
		${EndForEachGenericImage}
		Pop $0
		#WriteRegStr HKCR "Applications\LibrePaint.exe\DefaultIcon" \
		#                 "" "$\"${KRITA_SHELLEX_DIR}\krita.ico$\",0"
		WriteRegStr HKCR "Applications\LibrePaint.exe\shell\open\command" \
						 "" "$\"${KritaExePath}$\" $\"%1$\""
		# This `FriendlyAppName` value is undocumented but is used in practice
		WriteRegStr HKCR "Applications\LibrePaint.exe\shell\open" \
						 "FriendlyAppName" "${LIBREPAINT_APPNAME}"
	${EndIf}
!macroend
!define Krita_RegisterFileAssociation '!insertmacro Krita_RegisterFileAssociation_Macro'

!macro Krita_UnregisterFileAssociation_Macro
	Delete ${KRITA_SHELLEX_DIR}\kritafile.ico
	Delete ${KRITA_SHELLEX_DIR}\krita.ico
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.Document" "TypeOverlay"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" "TypeOverlay"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.OpenRaster" "TypeOverlay"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.PaintopPreset" "TypeOverlay"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.GenericImage" "TypeOverlay"
	# TODO: Maybe refine these a bit
	DeleteRegValue HKLM "Software\RegisteredApplications" "${LIBREPAINT_APPNAME}"
	DeleteRegKey HKLM "${LIBREPAINT_REGROOT}\Capabilities"
	DeleteRegKey HKCR "Applications\LibrePaint.exe"
	${LibrePaint_ReleaseExtension} ".kra" "${LIBREPAINT_PROGID}.Document"
	${LibrePaint_ReleaseExtension} ".krz" "${LIBREPAINT_PROGID}.ArchiveDocument"
	${LibrePaint_ReleaseExtension} ".ora" "${LIBREPAINT_PROGID}.OpenRaster"
	DeleteRegValue HKCR ".kpp\OpenWithProgIds" "${LIBREPAINT_PROGID}.PaintopPreset"
	Push $0
	${ForEachGenericImage} $0
		DeleteRegValue HKCR "$0\OpenWithProgIds" "${LIBREPAINT_PROGID}.GenericImage"
		# TODO: Delete only if there are no subkeys and values
		# /ifempty only check for subkeys but ignores all values
		#DeleteRegKey /ifempty HKCR "$0\OpenWithProgIds"
		#DeleteRegKey /ifempty HKCR "$0"
	${EndForEachGenericImage}
	Pop $0
	DeleteRegKey HKCR "${LIBREPAINT_PROGID}.Document"
	DeleteRegKey HKCR "${LIBREPAINT_PROGID}.ArchiveDocument"
	DeleteRegKey HKCR "${LIBREPAINT_PROGID}.OpenRaster"
	DeleteRegKey HKCR "${LIBREPAINT_PROGID}.PaintopPreset"
	DeleteRegKey HKCR "${LIBREPAINT_PROGID}.GenericImage"
!macroend
!define Krita_UnregisterFileAssociation '!insertmacro Krita_UnregisterFileAssociation_Macro'

# The .procreate thumbnail provider. .procreate belongs to another
# application, so LibrePaint registers its provider only on a machine where
# nothing handles the type yet: when .procreate already has a default
# program, or a thumbnail handler other than this one on the extension or on
# that program's ProgID, nothing is written. A handler this installer wrote
# before does not count, so a reinstallation registers it again. Without the
# handler key nothing would reach the DLL, so the DLL and its CLSID are
# skipped as well. Only the thumbnail handler key of the extension is
# written: no default program is registered.
!macro LibrePaint_RegisterProcreateThumbnail_Macro
	SetRegView 64
	Push $R8
	Push $R9
	StrCpy $R8 ""
	ReadRegStr $R9 HKCR ".procreate\shellex\{E357FCCD-A995-4576-B01F-234630154E96}" ""
	${If} $R9 != ""
	${AndIf} $R9 != "${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}"
		StrCpy $R8 "thumbnail handler $R9"
	${EndIf}
	ReadRegStr $R9 HKCR ".procreate" ""
	${If} $R9 != ""
		StrCpy $R8 "default program $R9"
	${EndIf}
	${If} $R9 != ""
		ReadRegStr $R9 HKCR "$R9\shellex\{E357FCCD-A995-4576-B01F-234630154E96}" ""
		${If} $R9 != ""
		${AndIf} $R9 != "${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}"
			StrCpy $R8 "thumbnail handler $R9"
		${EndIf}
	${EndIf}
	${If} $R8 == ""
		File "/oname=${KRITA_SHELLEX_DIR}\${LIBREPAINT_PROCREATETHUMBNAIL_DLL}" "${LIBREPAINT_PROCREATETHUMBNAIL_DLL}"
		WriteRegStr HKCR "CLSID\${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}" \
		                 "" "${LIBREPAINT_APPNAME} Procreate Thumbnail Provider"
		WriteRegStr HKCR "CLSID\${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}\InprocServer32" \
		                 "" "${KRITA_SHELLEX_DIR}\${LIBREPAINT_PROCREATETHUMBNAIL_DLL}"
		WriteRegStr HKCR "CLSID\${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}\InprocServer32" \
		                 "ThreadingModel" "Apartment"
		WriteRegStr HKCR ".procreate\shellex\{E357FCCD-A995-4576-B01F-234630154E96}" \
		                 "" "${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}"
	${Else}
		DetailPrint "Leaving .procreate to the existing $R8"
	${EndIf}
	Pop $R9
	Pop $R8
	SetRegView lastused
!macroend
!define LibrePaint_RegisterProcreateThumbnail '!insertmacro LibrePaint_RegisterProcreateThumbnail_Macro'

# Removes only what LibrePaint_RegisterProcreateThumbnail wrote: the handler
# key is deleted only while it still names this provider.
!macro LibrePaint_UnregisterProcreateThumbnail_Macro
	SetRegView 64
	Push $R9
	ReadRegStr $R9 HKCR ".procreate\shellex\{E357FCCD-A995-4576-B01F-234630154E96}" ""
	${If} $R9 == "${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}"
		DeleteRegKey HKCR ".procreate\shellex\{E357FCCD-A995-4576-B01F-234630154E96}"
		DeleteRegKey /ifempty HKCR ".procreate\shellex"
		DeleteRegKey /ifempty HKCR ".procreate"
	${EndIf}
	Pop $R9
	DeleteRegKey HKCR "CLSID\${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}"
	${RefreshShell}
	Sleep 200
	ClearErrors
	Delete "${KRITA_SHELLEX_DIR}\${LIBREPAINT_PROCREATETHUMBNAIL_DLL}"
	${If} ${Errors}
		Delete /REBOOTOK "${KRITA_SHELLEX_DIR}\${LIBREPAINT_PROCREATETHUMBNAIL_DLL}"
	${EndIf}
	SetRegView lastused
!macroend
!define LibrePaint_UnregisterProcreateThumbnail '!insertmacro LibrePaint_UnregisterProcreateThumbnail_Macro'

!macro Krita_RegisterShellExtension_Macro
	# Register as IThumbnailProvider
	WriteRegStr HKCR ".kra\shellex\{E357FCCD-A995-4576-B01F-234630154E96}" \
	                 "" "${KRITASHELLEX_CLSID_THUMBNAILPROVIDER}"
	WriteRegStr HKCR ".krz\shellex\{E357FCCD-A995-4576-B01F-234630154E96}" \
	                 "" "${KRITASHELLEX_CLSID_THUMBNAILPROVIDER}"
	WriteRegStr HKCR ".ora\shellex\{E357FCCD-A995-4576-B01F-234630154E96}" \
	                 "" "${KRITASHELLEX_CLSID_THUMBNAILPROVIDER}"
	# Set PerceivedType
	WriteRegStr HKCR ".kra" \
	                 "PerceivedType" "Image"
	WriteRegStr HKCR ".krz" \
	                 "PerceivedType" "Image"
	WriteRegStr HKCR ".ora" \
	                 "PerceivedType" "Image"
	# Set Property Lists
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.Document" \
	                 "PreviewDetails" "prop:System.DateModified;System.Size;System.DateCreated;*System.Image.Dimensions;*System.OfflineAvailability;*System.OfflineStatus;*System.SharedWith"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.Document" \
	                 "InfoTip" "prop:System.ItemTypeText;System.Image.Dimensions;*System.Size;System.DateModified"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.Document" \
	                 "FullDetails" "prop:System.Image.Dimensions;System.Image.HorizontalSize;System.Image.VerticalSize;System.Image.HorizontalResolution;System.Image.VerticalResolution;System.PropGroup.FileSystem;System.ItemNameDisplay;System.ItemTypeText;System.ItemFolderPathDisplay;System.Size;System.DateCreated;System.DateModified;System.FileAttributes;*System.OfflineAvailability;*System.OfflineStatus;*System.SharedWith;*System.FileOwner;*System.ComputerName"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" \
	                 "PreviewDetails" "prop:System.DateModified;System.Size;System.DateCreated;*System.Image.Dimensions;*System.OfflineAvailability;*System.OfflineStatus;*System.SharedWith"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" \
	                 "InfoTip" "prop:System.ItemTypeText;System.Image.Dimensions;*System.Size;System.DateModified"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" \
	                 "FullDetails" "prop:System.Image.Dimensions;System.Image.HorizontalSize;System.Image.VerticalSize;System.Image.HorizontalResolution;System.Image.VerticalResolution;System.PropGroup.FileSystem;System.ItemNameDisplay;System.ItemTypeText;System.ItemFolderPathDisplay;System.Size;System.DateCreated;System.DateModified;System.FileAttributes;*System.OfflineAvailability;*System.OfflineStatus;*System.SharedWith;*System.FileOwner;*System.ComputerName"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.OpenRaster" \
	                 "PreviewDetails" "prop:System.DateModified;System.Size;System.DateCreated;*System.Image.Dimensions;*System.OfflineAvailability;*System.OfflineStatus;*System.SharedWith"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.OpenRaster" \
	                 "InfoTip" "prop:System.ItemTypeText;System.Image.Dimensions;*System.Size;System.DateModified"
	WriteRegStr HKCR "${LIBREPAINT_PROGID}.OpenRaster" \
	                 "FullDetails" "prop:System.Image.Dimensions;System.Image.HorizontalSize;System.Image.VerticalSize;System.Image.HorizontalResolution;System.Image.VerticalResolution;System.PropGroup.FileSystem;System.ItemNameDisplay;System.ItemTypeText;System.ItemFolderPathDisplay;System.Size;System.DateCreated;System.DateModified;System.FileAttributes;*System.OfflineAvailability;*System.OfflineStatus;*System.SharedWith;*System.FileOwner;*System.ComputerName"
!macroend
!define Krita_RegisterShellExtension '!insertmacro Krita_RegisterShellExtension_Macro'

!macro Krita_UnregisterShellExtension_Macro
	DeleteRegKey HKCR ".kra\shellex\{E357FCCD-A995-4576-B01F-234630154E96}"
	DeleteRegKey /ifempty HKCR ".kra\shellex"
	DeleteRegKey HKCR ".krz\shellex\{E357FCCD-A995-4576-B01F-234630154E96}"
	DeleteRegKey /ifempty HKCR ".krz\shellex"
	DeleteRegKey HKCR ".ora\shellex\{E357FCCD-A995-4576-B01F-234630154E96}"
	DeleteRegKey /ifempty HKCR ".ora\shellex"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.Document" "PreviewDetails"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.Document" "InfoTip"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.Document" "FullDetails"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" "PreviewDetails"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" "InfoTip"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.ArchiveDocument" "FullDetails"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.OpenRaster" "PreviewDetails"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.OpenRaster" "InfoTip"
	DeleteRegValue HKCR "${LIBREPAINT_PROGID}.OpenRaster" "FullDetails"
!macroend
!define Krita_UnregisterShellExtension '!insertmacro Krita_UnregisterShellExtension_Macro'
