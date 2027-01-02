
;; fileqsup and infsupp function pointers to be initialized by the user of this library
;;@ extern SpFileExports
;;@ extern SpInfExports

;; infsupp
@ cdecl INF_GetDataField(ptr long ptr)  ## -private

;; filesup
@ cdecl ConcatPathsV(ptr long long ptr)
@ cdecl CombinePathsV(ptr long long ptr)
@ varargs ConcatPaths(ptr long long)
@ varargs CombinePaths(ptr long long)
@ cdecl SetupCopyFile(wstr wstr long)
@ cdecl SetupDeleteFile(wstr long)
@ cdecl SetupMoveFile(wstr wstr long)

;; genlist
@ stdcall CreateGenericList()
@ stdcall DestroyGenericList(ptr long)
@ stdcall GetCurrentListEntry(ptr)
@ stdcall GetFirstListEntry(ptr)
@ stdcall GetNextListEntry(ptr)
@ stdcall GetListEntryData(ptr)
@ stdcall GetNumberOfListEntries(ptr)
@ stdcall SetCurrentListEntry(ptr ptr)

;; partlist
@ stdcall CreatePartitionList()
@ stdcall CreatePartition(ptr ptr int64 ptr)
@ stdcall DeletePartition(ptr ptr ptr)
@ stdcall DestroyPartitionList(ptr)
@ stdcall GetNextPartition(ptr ptr)
@ stdcall GetPrevPartition(ptr ptr)
@ stdcall GetAdjUnpartitionedEntry(ptr long)
@ stdcall PartitionCreateChecks(ptr int64 ptr)
@ cdecl -ret64 RoundingDivide(int64 int64)
;;;;
@ cdecl IsEfiSystemPartition(ptr)
@ cdecl IsPartitionActive(ptr)          ## -private
@ cdecl FindFreeSpaceOnDisk(ptr long long)
@ cdecl FindPreferredFreeSpace(ptr long wstr)
@ cdecl SelectPartition(ptr long long)
@ cdecl SelectPartitionByTableNumber(ptr long long)
@ cdecl IsMbrDiskUnusableForUefi(ptr)
@ cdecl GetUefiInstallRefusal(ptr)
@ cdecl WasEfiFallbackLoaderKept()
@ cdecl -ret64 GetEfiPartitionsOverhead(ptr)

;; partinfo
@ stdcall LookupPartitionTypeString(long ptr)

;; osdetect
@ stdcall CreateNTOSInstallationsList(ptr)
@ stdcall GetUpdateSystemPartition(ptr ptr)
@ stdcall FindSubStrI(wstr wstr)

;; settings
@ cdecl CreateComputerTypeList(ptr)
@ cdecl CreateDisplayDriverList(ptr)
@ cdecl CreateKeyboardDriverList(ptr)
@ cdecl CreateKeyboardLayoutList(ptr wstr ptr)
@ cdecl CreateLanguageList(ptr ptr)
@ cdecl GetDefaultLanguageIndex()

;; mui
@ cdecl MUIDefaultKeyboardLayout(wstr)
@ cdecl MUIGetOEMCodePage(wstr)         ## -private

;; setuplib
@ stdcall CheckUnattendedSetup(ptr)
@ stdcall DisableUnattendedSetup()
@ stdcall GetAutounattendError()
@ stdcall AutounattendNoDestination()
@ stdcall AutounattendIsXml()
@ stdcall AutounattendTimeoutContinues()
@ stdcall SetupLogLine(str)
@ varargs SetupLogFormat(str)
@ stdcall FinishSetup(ptr)
@ stdcall IsValidInstallDirectory(wstr)
@ stdcall IsInstallDirectoryInUse(ptr)
@ stdcall InitDestinationPaths(ptr wstr ptr)
@ stdcall InitializeSetup(ptr ptr ptr ptr)
@ stdcall InitSystemPartition(ptr ptr ptr ptr ptr)
@ stdcall InstallSetupInfFile(ptr)
@ stdcall ComponentsLoadRecorded(wstr long wstr)
@ stdcall UpdateRegistry(ptr long ptr long wstr ptr ptr)
@ stdcall PrepareRegistryUpdate(ptr)

;; fsutil
@ stdcall FsVolCommitOpsQueue(ptr ptr ptr ptr ptr)
@ stdcall GetRegisteredFileSystems(long ptr)

;; install
@ stdcall PrepareFileCopy(ptr ptr)
@ stdcall ClearUpdateDirectory(ptr ptr ptr)
@ stdcall DoFileCopy(ptr ptr ptr)
@ stdcall ComponentsMeasure(ptr)

;; components
@ stdcall ComponentsLoad(wstr long)
@ stdcall ComponentsFree(ptr)
@ stdcall ComponentProfileName(long)
@ stdcall ComponentsToggle(long ptr long long long ptr ptr ptr)
@ stdcall ComponentsApplicableMask(long ptr)
@ stdcall -ret64 ComponentsBytesLeftOut(ptr long)
@ stdcall -ret64 ComponentsInstalledBytes(ptr long)
@ stdcall ComponentsSetChoice(ptr long long)
@ stdcall ComponentsProfileSelection(ptr long)
@ stdcall ComponentsGetText(ptr long wstr ptr long)
@ stdcall ComponentsGetProfileText(ptr long long ptr long)
@ stdcall ComponentsGetName(ptr long ptr long)

;; bootsup
@ stdcall InstallBootManagerAndBootEntries(long ptr ptr ptr ptr ptr)
@ stdcall AddPartitionBootEntry(ptr long long ptr ptr)
@ stdcall InstallBootcodeToRemovable(long ptr ptr ptr)
