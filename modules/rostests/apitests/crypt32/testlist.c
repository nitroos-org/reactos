
#define STANDALONE
#include <apitest.h>

extern void func_CertChainEngine(void);
extern void func_CertEnumSystemStore(void);
extern void func_CertEnumSystemStoreLocation(void);
extern void func_ChainCaEku(void);
extern void func_ChainErrors(void);
extern void func_ChainInfoStatus(void);
extern void func_ChainKeyUsage(void);
extern void func_ChainRootAdded(void);
extern void func_ChainServerName(void);
extern void func_ChainSources(void);
extern void func_ChainTrust(void);
extern void func_EmptyObjectId(void);
extern void func_ProtectDataKeys(void);
extern void func_RootStoreSeed(void);
extern void func_UserRootStore(void);
extern void func_CryptExportPublicKeyInfoFromBCryptKeyHandle(void);
extern void func_CryptProtectMemory(void);
extern void func_CryptTimeStamp(void);
extern void func_CryptStringToBinaryStrict(void);
extern void func_DecodeBufferSize(void);
extern void func_DecodeCertArray(void);
extern void func_DecodeLengths(void);
extern void func_DecodeOcsp(void);

const struct test winetest_testlist[] =
{
    { "CertChainEngine", func_CertChainEngine },
    { "CertEnumSystemStore", func_CertEnumSystemStore },
    { "CertEnumSystemStoreLocation", func_CertEnumSystemStoreLocation },
    { "ChainCaEku", func_ChainCaEku },
    { "ChainErrors", func_ChainErrors },
    { "ChainInfoStatus", func_ChainInfoStatus },
    { "ChainKeyUsage", func_ChainKeyUsage },
    { "ChainRootAdded", func_ChainRootAdded },
    { "ChainServerName", func_ChainServerName },
    { "ChainSources", func_ChainSources },
    { "ChainTrust", func_ChainTrust },
    { "EmptyObjectId", func_EmptyObjectId },
    { "ProtectDataKeys", func_ProtectDataKeys },
    { "RootStoreSeed", func_RootStoreSeed },
    { "UserRootStore", func_UserRootStore },
    { "CryptExportPublicKeyInfoFromBCryptKeyHandle", func_CryptExportPublicKeyInfoFromBCryptKeyHandle },
    { "CryptProtectMemory", func_CryptProtectMemory },
    { "CryptTimeStamp", func_CryptTimeStamp },
    { "CryptStringToBinaryStrict", func_CryptStringToBinaryStrict },
    { "DecodeBufferSize", func_DecodeBufferSize },
    { "DecodeCertArray", func_DecodeCertArray },
    { "DecodeLengths", func_DecodeLengths },
    { "DecodeOcsp", func_DecodeOcsp },

    { 0, 0 }
};
