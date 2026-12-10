@ stub CreateString
@ stub CreateXamlUIPresenter
@ stub DeleteString
@ stub DisableDeferredInvoke
@ stdcall -private DllCanUnloadNow()
@ stdcall -private DllGetActivationFactory(ptr ptr)
@ stdcall -private DllMain(long long ptr)
@ stub GetDependencyObjectAddress
@ stub GetErrorContextIndex
@ stub GetGlobalModuleParams
@ stub GetStringLen
@ stub GetStringRawBuffer
@ stub InitializeXamlDiagnosticsEx
@ stub OverrideXamlMetadataProvider
@ stub OverrideXamlResourcePropertyBag

# Wine internal: kernelbase starts the XAML component early (BNPAD-23)
@ stdcall -private __wine_xaml_start_component()
