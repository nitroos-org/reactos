
list(APPEND SOURCE
    AppendChild.c
    AttributeEntities.c
    AttributeTypedValue.c
    BoundsCheck.c
    DOMDocument.c
    DOMSelection.c
    ExternalEntity.c
    LoadDocumentObject.c
    NamespaceManager.c
    NodeInterface.c
    NodeOfCaller.c
    PersistMoniker.c
    ProcessorParameter.c
    SaxAttributes.c
    SaxEntities.c
    SchemaCache.c
    UntrustedLoad.c
    XPathFunc.c
    XmlCatalog.c
    XsltPolicy.c
    XsltProcessor.c
    testlist.c)

add_executable(msxml3_apitest ${SOURCE})
set_module_type(msxml3_apitest win32cui)
target_link_libraries(msxml3_apitest uuid)
add_importlibs(msxml3_apitest ws2_32 urlmon user32 shlwapi oleaut32 ole32 msvcrt kernel32)
add_rostests_file(TARGET msxml3_apitest)
