@ stdcall -private DllCanUnloadNow()
@ stdcall -private DllGetActivationFactory(ptr ptr)
@ stdcall -private DllGetClassObject(ptr ptr ptr)
@ stdcall -private DllRegisterServer()
@ stdcall -private DllUnregisterServer()
@ stub CreateControlInput
@ stub CreateControlInputEx
@ stdcall WineUICreateCoreWindow(ptr)
@ stdcall WineUICreateIslandCoreWindow(ptr)
@ stdcall WineUIDetachCoreWindow(ptr)
@ stdcall WineUIExitCoreWindow(ptr)
