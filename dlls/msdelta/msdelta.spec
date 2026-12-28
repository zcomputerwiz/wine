@ stdcall ApplyDeltaA(int64 str str str)
@ stdcall -arch=win32 ApplyDeltaB(int64 ptr long long ptr long long ptr)
@ stdcall -arch=win64 ApplyDeltaB(int64 ptr ptr ptr)
@ stdcall -arch=win32 ApplyDeltaProvidedB(int64 ptr long long ptr long long ptr long)
@ stdcall -arch=win64 ApplyDeltaProvidedB(int64 ptr ptr ptr long)
@ stdcall ApplyDeltaW(int64 wstr wstr wstr)
@ stub CreateDeltaA
@ stub CreateDeltaB
@ stub CreateDeltaW
@ stdcall DeltaFree(ptr)
@ stub DeltaNormalizeProvidedB
@ stdcall GetDeltaInfoA(str ptr)
@ stdcall -arch=win32 GetDeltaInfoB(ptr long long ptr)
@ stdcall -arch=win64 GetDeltaInfoB(ptr ptr)
@ stdcall GetDeltaInfoW(wstr ptr)
@ stub GetDeltaSignatureA
@ stub GetDeltaSignatureB
@ stub GetDeltaSignatureW
