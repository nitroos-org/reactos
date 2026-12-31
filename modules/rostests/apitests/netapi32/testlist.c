/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Test list
 * COPYRIGHT:   Copyright 2017 Colin Finck (colin@reactos.org)
 */

#define STANDALONE
#include <apitest.h>

extern void func_DavPaths(void);
extern void func_DsRoleGetPrimaryDomainInformation(void);
extern void func_LsarSetInformationTrustedDomain(void);
extern void func_NetApiLeak(void);
extern void func_NetCallsWithoutData(void);
extern void func_NetDisplay(void);
extern void func_NetDisplayCollation(void);
extern void func_NetEnum(void);
extern void func_NetlogonServiceStart(void);
extern void func_NetGetAadJoinInformation(void);
extern void func_NetLocalGroup(void);
extern void func_NetLocalGroupServiceMember(void);
extern void func_NetLocalGroupUnknownMember(void);
extern void func_NetScheduleJob(void);
extern void func_NetJoinDomainWorkgroup(void);
extern void func_NetWkstaSetInfoNull(void);
extern void func_NetServerGetInfo(void);
extern void func_NetUserFlags(void);
extern void func_NetUserPassword(void);
extern void func_NetShare(void);
extern void func_NetrShareAdd(void);
extern void func_NetWkstaReadAccess(void);
extern void func_NetWkstaSetInfoAccess(void);
extern void func_NetWkstaUserGetInfo(void);
extern void func_NetlogonStopped(void);
extern void func_SamAccessCheck(void);
extern void func_SamGetAliasMembership(void);
extern void func_SamRequestChecks(void);
extern void func_SamRequestRefusals(void);
extern void func_SamLongNames(void);
extern void func_SamrConnect5(void);
extern void func_SamSetPasswordClass(void);
extern void func_SamSetPasswordClassLeftover(void);
extern void func_SamStringBounds(void);

const struct test winetest_testlist[] =
{
    { "DavPaths", func_DavPaths },
    { "DsRoleGetPrimaryDomainInformation", func_DsRoleGetPrimaryDomainInformation },
    { "LsarSetInformationTrustedDomain", func_LsarSetInformationTrustedDomain },
    { "NetApiLeak", func_NetApiLeak },
    { "NetCallsWithoutData", func_NetCallsWithoutData },
    { "NetDisplay", func_NetDisplay },
    { "NetDisplayCollation", func_NetDisplayCollation },
    { "NetEnum", func_NetEnum },
    { "NetlogonServiceStart", func_NetlogonServiceStart },
    { "NetGetAadJoinInformation", func_NetGetAadJoinInformation },
    { "NetLocalGroup", func_NetLocalGroup },
    { "NetLocalGroupServiceMember", func_NetLocalGroupServiceMember },
    { "NetLocalGroupUnknownMember", func_NetLocalGroupUnknownMember },
    { "NetScheduleJob", func_NetScheduleJob },
    { "NetJoinDomainWorkgroup", func_NetJoinDomainWorkgroup },
    { "NetWkstaSetInfoNull", func_NetWkstaSetInfoNull },
    { "NetServerGetInfo", func_NetServerGetInfo },
    { "NetShare", func_NetShare },
    { "NetUserFlags", func_NetUserFlags },
    { "NetUserPassword", func_NetUserPassword },
    { "NetrShareAdd", func_NetrShareAdd },
    { "NetWkstaReadAccess", func_NetWkstaReadAccess },
    { "NetWkstaSetInfoAccess", func_NetWkstaSetInfoAccess },
    { "NetWkstaUserGetInfo", func_NetWkstaUserGetInfo },
    { "NetlogonStopped", func_NetlogonStopped },
    { "SamAccessCheck", func_SamAccessCheck },
    { "SamGetAliasMembership", func_SamGetAliasMembership },
    { "SamRequestChecks", func_SamRequestChecks },
    { "SamRequestRefusals", func_SamRequestRefusals },
    { "SamLongNames", func_SamLongNames },
    { "SamrConnect5", func_SamrConnect5 },
    { "SamSetPasswordClass", func_SamSetPasswordClass },
    { "SamSetPasswordClassLeftover", func_SamSetPasswordClassLeftover },
    { "SamStringBounds", func_SamStringBounds },

    { 0, 0 }
};
