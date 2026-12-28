; Export thunks for the proxy DLL. Each exported name jumps through g_thunkTargets[i], which
; DllMain fills from the real system DLL (dinput8.dll or version.dll, chosen by our own filename).
; The order here must match kThunkNames in probe.cpp.

.data
PUBLIC g_thunkTargets
g_thunkTargets QWORD 32 DUP(0)

.code

THUNK MACRO name, idx
name PROC
    jmp qword ptr [g_thunkTargets + idx * 8]
name ENDP
ENDM

; dinput8.dll
THUNK T_DirectInput8Create, 0
THUNK T_DllCanUnloadNow, 1
THUNK T_DllGetClassObject, 2
THUNK T_DllRegisterServer, 3
THUNK T_DllUnregisterServer, 4
THUNK T_GetdfDIJoystick, 5
; version.dll
THUNK T_GetFileVersionInfoA, 6
THUNK T_GetFileVersionInfoByHandle, 7
THUNK T_GetFileVersionInfoExA, 8
THUNK T_GetFileVersionInfoExW, 9
THUNK T_GetFileVersionInfoSizeA, 10
THUNK T_GetFileVersionInfoSizeExA, 11
THUNK T_GetFileVersionInfoSizeExW, 12
THUNK T_GetFileVersionInfoSizeW, 13
THUNK T_GetFileVersionInfoW, 14
THUNK T_VerFindFileA, 15
THUNK T_VerFindFileW, 16
THUNK T_VerInstallFileA, 17
THUNK T_VerInstallFileW, 18
THUNK T_VerLanguageNameA, 19
THUNK T_VerLanguageNameW, 20
THUNK T_VerQueryValueA, 21
THUNK T_VerQueryValueW, 22

END
