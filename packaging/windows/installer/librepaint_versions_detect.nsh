# Derived from KritaShellExtension v1.2.4d (MIT, Copyright (c) 2016-2022
# Alvin Wong). LibrePaint changes: every registry name moves from Krita to
# ${LIBREPAINT_APPNAME}, an extension keeps the default program it already
# has, and the uninstaller removes only the values this installer wrote.
# The MSI detection of Krita 2.x is dropped: this installer never removes Krita.

!macro DetectKritaNsis_Macro VersionOut BitsOut InstallLocationOut
	push $0
	push $1
	StrCpy $1 0

	SetRegView 64

	ClearErrors
	ReadRegStr $0 HKLM "${LIBREPAINT_REGROOT}" "Version"
	${If} ${Errors}
		StrCpy $1 1
	${EndIF}
	push $0

	ReadRegDWORD $0 HKLM "${LIBREPAINT_REGROOT}" "x64"
	${If} $0 == 1
		push 64
	${Else}
		push 32
	${EndIf}

	ClearErrors
	ReadRegStr $0 HKLM "${LIBREPAINT_REGROOT}" "InstallLocation"
	${If} ${Errors}
		StrCpy $1 1
	${EndIF}
	push $0

	SetRegView lastused
	${If} $1 == 1
		# Has Error
		pop $1
		pop $1
		pop $1
		pop $1
		pop $0
		StrCpy ${VersionOut} ""
		StrCpy ${BitsOut} ""
		StrCpy ${InstallLocationOut} ""
	${Else}
		exch 3
		pop $1
		exch 3
		pop $0
		pop ${VersionOut}
		pop ${InstallLocationOut}
		pop ${BitsOut}
	${EndIf}
!macroEnd
!define DetectKritaNsis '!insertmacro DetectKritaNsis_Macro'
