/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the translation of a Windows autounattend.xml into the text of an unattend.inf
 *              (AutounattendTranslate): the mapped settings, the ignored elements, and the refusal of
 *              files that are not well formed, exceed a bound or use another encoding.
 *              All passwords are throwaway strings made for this test.
 */

#include "precomp.h"

static CHAR LogText[32768];

static VOID
NTAPI
LogHook(_In_ PCSTR Text)
{
    strncat(LogText, Text, sizeof(LogText) - strlen(LogText) - 3);
    strcat(LogText, "\n");
}

static NTSTATUS
Translate(const VOID *Data, ULONG Size, PCSTR Arch, PSTR *Inf, PCSTR *Error)
{
    static CHAR ErrorText[300];
    ULONG Length;
    NTSTATUS Status;

    LogText[0] = 0;
    *Inf = NULL;
    Status = AutounattendTranslate(Data, Size, Arch, LogHook, Inf, &Length, ErrorText, sizeof(ErrorText));
    *Error = ErrorText;
    return Status;
}

static NTSTATUS
TranslateStr(PCSTR Xml, PSTR *Inf, PCSTR *Error)
{
    return Translate(Xml, (ULONG)strlen(Xml), "amd64", Inf, Error);
}

static const CHAR Full[] =
    "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<!-- a sample written for this test -->\n"
    "<unattend xmlns=\"urn:schemas-microsoft-com:unattend\" xmlns:wcm=\"http://schemas.microsoft.com/WMIConfig/2002/State\">\n"
    "  <settings pass=\"windowsPE\">\n"
    "    <component name=\"Microsoft-Windows-International-Core-WinPE\" processorArchitecture=\"amd64\" publicKeyToken=\"x\" language=\"neutral\">\n"
    "      <SetupUILanguage><UILanguage>de-DE</UILanguage></SetupUILanguage>\n"
    "      <InputLocale>0407:00000407</InputLocale>\n"
    "      <UserLocale>de-DE</UserLocale>\n"
    "    </component>\n"
    "    <component name=\"Microsoft-Windows-Setup\" processorArchitecture=\"amd64\">\n"
    "      <DiskConfiguration>\n"
    "        <Disk wcm:action=\"add\"><DiskID>1</DiskID><WillWipeDisk>true</WillWipeDisk>\n"
    "          <CreatePartitions><CreatePartition wcm:action=\"add\"><Order>1</Order><Type>Primary</Type><Size>20480</Size></CreatePartition></CreatePartitions>\n"
    "          <ModifyPartitions><ModifyPartition wcm:action=\"add\"><Order>1</Order><PartitionID>1</PartitionID><Format>NTFS</Format><Label>Sys</Label><Letter>C</Letter></ModifyPartition></ModifyPartitions>\n"
    "        </Disk>\n"
    "      </DiskConfiguration>\n"
    "      <ImageInstall><OSImage><InstallTo><DiskID>1</DiskID><PartitionID>1</PartitionID></InstallTo></OSImage></ImageInstall>\n"
    "      <UserData><AcceptEula>true</AcceptEula><FullName>Test Owner</FullName><Organization>Test Org</Organization><ProductKey><Key>AAAAA-BBBBB</Key></ProductKey></UserData>\n"
    "    </component>\n"
    "  </settings>\n"
    "  <settings pass=\"oobeSystem\">\n"
    "    <component name=\"Microsoft-Windows-Shell-Setup\" processorArchitecture=\"amd64\">\n"
    "      <ComputerName>TESTPC01</ComputerName>\n"
    "      <RegisteredOwner>Real Owner</RegisteredOwner>\n"
    "      <TimeZone>W. Europe Standard Time</TimeZone>\n"
    "      <UserAccounts>\n"
    "        <AdministratorPassword><Value>Adm-Throwaway-1</Value><PlainText>true</PlainText></AdministratorPassword>\n"
    "        <LocalAccounts><LocalAccount wcm:action=\"add\"><Name>alice</Name><DisplayName>Alice T</DisplayName><Group>Users</Group>\n"
    "          <Password><Value>Alice-Throwaway-2</Value><PlainText>true</PlainText></Password></LocalAccount></LocalAccounts>\n"
    "      </UserAccounts>\n"
    "      <AutoLogon><Enabled>true</Enabled><Username>alice</Username><LogonCount>2</LogonCount></AutoLogon>\n"
    "      <FirstLogonCommands>\n"
    "        <SynchronousCommand wcm:action=\"add\"><Order>2</Order><CommandLine>cmd /c echo two &gt; %PUBLIC%\\two.txt</CommandLine><Description>second</Description></SynchronousCommand>\n"
    "        <SynchronousCommand wcm:action=\"add\"><Order>1</Order><CommandLine>cmd /c echo one &gt; %PUBLIC%\\one.txt</CommandLine></SynchronousCommand>\n"
    "      </FirstLogonCommands>\n"
    "      <Display><ColorDepth>32</ColorDepth><HorizontalResolution>1024</HorizontalResolution><VerticalResolution>768</VerticalResolution></Display>\n"
    "      <OOBE><HideEULAPage>true</HideEULAPage><ProtectYourPC>3</ProtectYourPC></OOBE>\n"
    "    </component>\n"
    "    <component name=\"Microsoft-Windows-Shell-Setup\" processorArchitecture=\"x86\"><ComputerName>OTHERARCH</ComputerName></component>\n"
    "    <component name=\"Microsoft-Windows-International-Core\" processorArchitecture=\"amd64\"><UILanguage>fr-FR</UILanguage></component>\n"
    "  </settings>\n"
    "  <settings pass=\"specialize\">\n"
    "    <component name=\"Microsoft-Windows-TCPIP\" processorArchitecture=\"amd64\"><Interfaces><Interface wcm:action=\"add\">\n"
    "      <Ipv4Settings><DhcpEnabled>false</DhcpEnabled></Ipv4Settings>\n"
    "      <UnicastIpAddresses><IpAddress wcm:action=\"add\" wcm:keyValue=\"1\">10.0.2.15/24</IpAddress></UnicastIpAddresses>\n"
    "      <Routes><Route wcm:action=\"add\"><Identifier>0</Identifier><Prefix>0.0.0.0/0</Prefix><NextHopAddress>10.0.2.2</NextHopAddress></Route></Routes>\n"
    "    </Interface></Interfaces></component>\n"
    "    <component name=\"Microsoft-Windows-DNS-Client\" processorArchitecture=\"amd64\"><Interfaces><Interface wcm:action=\"add\">\n"
    "      <DNSServerSearchOrder><IpAddress wcm:action=\"add\" wcm:keyValue=\"1\">10.0.2.3</IpAddress></DNSServerSearchOrder></Interface></Interfaces></component>\n"
    "    <component name=\"Microsoft-Windows-Deployment\" processorArchitecture=\"amd64\"><RunSynchronous><RunSynchronousCommand><Order>1</Order><Path>x</Path></RunSynchronousCommand></RunSynchronous></component>\n"
    "  </settings>\n"
    "</unattend>\n";

static VOID
CheckHas(PCSTR Inf, PCSTR Needle, PCSTR What)
{
    ok(strstr(Inf, Needle) != NULL, "%s: '%s' is missing from the answer text:\n%s\n", What, Needle, Inf);
}

static VOID
CheckHasNot(PCSTR Inf, PCSTR Needle, PCSTR What)
{
    ok(strstr(Inf, Needle) == NULL, "%s: '%s' must not be in the answer text:\n%s\n", What, Needle, Inf);
}

static VOID
TestMapping(VOID)
{
    PSTR Inf;
    PCSTR Error;
    NTSTATUS Status = TranslateStr(Full, &Inf, &Error);

    ok(NT_SUCCESS(Status), "the full sample is refused: %s\n", Error);
    if (!NT_SUCCESS(Status))
        return;
    CheckHas(Inf, "[Unattend]", "section");
    CheckHas(Inf, "Signature = \"$ReactOS$\"", "signature");
    CheckHas(Inf, "UnattendSetupEnabled = yes", "enabled");
    CheckHas(Inf, "LocaleID = 040c", "language: UILanguage (fr-FR) comes before SetupUILanguage and UserLocale (de-DE)");
    CheckHas(Inf, "KeyboardLayout = 00000407", "keyboard");
    CheckHas(Inf, "DestinationDiskNumber = 1", "disk");
    CheckHas(Inf, "DestinationPartitionNumber = 1", "partition");
    CheckHas(Inf, "AutoPartition = 1", "auto partition");
    CheckHas(Inf, "PartitionSizeMB = 20480", "size");
    CheckHas(Inf, "FsType = NTFS", "file system");
    CheckHas(Inf, "FormatPartition = 1", "format");
    CheckHas(Inf, "FullName = \"Real Owner\"", "owner (RegisteredOwner wins over UserData)");
    CheckHas(Inf, "OrgName = \"Test Org\"", "organization");
    CheckHas(Inf, "ComputerName = \"TESTPC01\"", "computer name");
    CheckHasNot(Inf, "OTHERARCH", "component of the other architecture");
    CheckHas(Inf, "TimeZone = \"W. Europe Standard Time\"", "time zone");
    CheckHas(Inf, "AdminPassword = \"Adm-Throwaway-1\"", "administrator password");
    CheckHas(Inf, "[UserAccount]", "account section");
    CheckHas(Inf, "Name = \"alice\"", "account name");
    CheckHas(Inf, "Password = \"Alice-Throwaway-2\"", "account password");
    CheckHas(Inf, "AutoLogon = yes", "automatic logon");
    CheckHas(Inf, "AutoLogonCount = 2", "logon count");
    CheckHas(Inf, "[Network]", "network section");
    CheckHas(Inf, "Mode = static", "static");
    CheckHas(Inf, "IPAddress = 10.0.2.15", "address");
    CheckHas(Inf, "PrefixLength = 24", "prefix");
    CheckHas(Inf, "Gateway = 10.0.2.2", "gateway");
    CheckHas(Inf, "DNS = \"10.0.2.3\"", "dns");
    CheckHas(Inf, "XResolution = 1024", "display");
    CheckHas(Inf, "BitsPerPel = 32", "depth");
    {
        PCSTR One = strstr(Inf, "echo one > %PUBLIC%\\one.txt");
        PCSTR Two = strstr(Inf, "echo two > %PUBLIC%\\two.txt");

        ok(One && Two && One < Two, "first-logon commands are not in the order of their Order attribute:\n%s\n", Inf);
        CheckHas(Inf, "[FirstLogon]", "first logon section");
    }

    /* the log: ignored elements named, passwords never */
    ok(strstr(LogText, "ignored settings[oobeSystem]/component[Microsoft-Windows-Shell-Setup]/OOBE/HideEULAPage") != NULL,
       "an ignored element is not named in the log:\n%s\n", LogText);
    ok(strstr(LogText, "ProductKey") != NULL, "the product key element is not named as ignored\n");
    ok(strstr(LogText, "AAAAA-BBBBB") == NULL, "the product key text is in the log\n");
    ok(strstr(LogText, "Adm-Throwaway-1") == NULL && strstr(LogText, "Alice-Throwaway-2") == NULL, "a password is in the log:\n%s\n", LogText);
    ok(strstr(LogText, "Microsoft-Windows-Deployment") != NULL, "the Deployment component is not named as ignored\n");
    ok(strstr(LogText, "processorArchitecture x86") != NULL, "the component of the other architecture is not named\n");
    ok(strstr(LogText, "given") != NULL, "no line says that a password was given\n");
    AutounattendFree(Inf);

    /* the same file on x86: the amd64 components are the ones ignored */
    Status = Translate(Full, (ULONG)strlen(Full), "x86", &Inf, &Error);
    ok(NT_SUCCESS(Status), "the sample is refused on x86: %s\n", Error);
    if (NT_SUCCESS(Status))
    {
        CheckHas(Inf, "ComputerName = \"OTHERARCH\"", "x86 setup takes the x86 component");
        CheckHasNot(Inf, "TESTPC01", "x86 setup ignores the amd64 component");
        AutounattendFree(Inf);
    }
}

static VOID
TestEncodings(VOID)
{
    PSTR Inf, Inf2;
    PCSTR Error;
    static const CHAR Small[] = "<unattend><settings pass=\"specialize\"><component name=\"Microsoft-Windows-Shell-Setup\">"
                                "<ComputerName>UTFPC</ComputerName></component></settings></unattend>";
    WCHAR Wide[256];
    UCHAR Buf[1024];
    ULONG i, n = (ULONG)strlen(Small);
    NTSTATUS Status;

    /* UTF-8 without and with a byte order mark */
    Status = TranslateStr(Small, &Inf, &Error);
    ok(NT_SUCCESS(Status), "plain UTF-8 refused: %s\n", Error);
    if (!NT_SUCCESS(Status))
        return;
    CheckHas(Inf, "ComputerName = \"UTFPC\"", "UTF-8");

    /* UTF-16 little and big endian, with a mark: the same result */
    for (i = 0; i < n; ++i)
        Wide[i] = (WCHAR)(UCHAR)Small[i];
    Buf[0] = 0xFF; Buf[1] = 0xFE;
    memcpy(Buf + 2, Wide, n * 2);
    Status = Translate(Buf, 2 + n * 2, "amd64", &Inf2, &Error);
    ok(NT_SUCCESS(Status), "UTF-16LE with a mark refused: %s\n", Error);
    if (NT_SUCCESS(Status))
    {
        ok(!strcmp(Inf, Inf2), "UTF-16LE gives another answer text than UTF-8\n");
        AutounattendFree(Inf2);
    }
    Buf[0] = 0xFE; Buf[1] = 0xFF;
    for (i = 0; i < n; ++i)
    {
        Buf[2 + 2 * i] = 0;
        Buf[3 + 2 * i] = (UCHAR)Small[i];
    }
    Status = Translate(Buf, 2 + n * 2, "amd64", &Inf2, &Error);
    ok(NT_SUCCESS(Status), "UTF-16BE with a mark refused: %s\n", Error);
    if (NT_SUCCESS(Status))
    {
        ok(!strcmp(Inf, Inf2), "UTF-16BE gives another answer text than UTF-8\n");
        AutounattendFree(Inf2);
    }
    /* UTF-16 without a mark */
    for (i = 0; i < n; ++i)
    {
        Buf[2 * i] = (UCHAR)Small[i];
        Buf[2 * i + 1] = 0;
    }
    Status = Translate(Buf, n * 2, "amd64", &Inf2, &Error);
    ok(!NT_SUCCESS(Status) && !Inf2 && Error[0], "UTF-16 without a mark is accepted\n");
    AutounattendFree(Inf);

    /* wrong encoding: a Latin-1 byte, an encoding declaration of another code page, truncated and overlong UTF-8 */
    {
        static const CHAR Latin1[] = "<unattend><x>caf\xE9</x></unattend>";
        static const CHAR Decl1252[] = "<?xml version=\"1.0\" encoding=\"windows-1252\"?><unattend/>";
        static const CHAR Overlong[] = "<unattend><x>\xC0\xAF</x></unattend>";
        static const CHAR Truncated[] = "<unattend><x>\xE2\x82";

        Status = TranslateStr(Latin1, &Inf, &Error);
        ok(!NT_SUCCESS(Status) && !Inf, "a Latin-1 byte in a UTF-8 file is accepted\n");
        Status = TranslateStr(Decl1252, &Inf, &Error);
        ok(!NT_SUCCESS(Status) && !Inf, "encoding=windows-1252 is accepted\n");
        Status = TranslateStr(Overlong, &Inf, &Error);
        ok(!NT_SUCCESS(Status) && !Inf, "an overlong UTF-8 sequence is accepted\n");
        Status = TranslateStr(Truncated, &Inf, &Error);
        ok(!NT_SUCCESS(Status) && !Inf, "a truncated UTF-8 sequence is accepted\n");
    }
}

static VOID
TestMalformed(VOID)
{
    static const struct { PCSTR Name; PCSTR Xml; } Bad[] =
    {
        { "empty", "" },
        { "not xml", "hello" },
        { "truncated", "<unattend><settings pass=\"x\"><component name=\"y\">" },
        { "mismatched end tag", "<unattend><a></b></unattend>" },
        { "two roots", "<unattend/><unattend/>" },
        { "content after the root", "<unattend/>junk" },
        { "wrong root", "<other/>" },
        { "DTD", "<!DOCTYPE unattend [<!ENTITY a \"b\">]><unattend/>" },
        { "external entity", "<!DOCTYPE x [<!ENTITY e SYSTEM \"file:///etc/passwd\">]><unattend>&e;</unattend>" },
        { "undefined entity", "<unattend>&nbsp;</unattend>" },
        { "bad character reference", "<unattend>&#0;</unattend>" },
        { "unquoted attribute", "<unattend a=b/>" },
        { "attribute without value", "<unattend a/>" },
        { "attribute twice", "<unattend a=\"1\" a=\"2\"/>" },
        { "lt in attribute", "<unattend a=\"<\"/>" },
        { "unterminated comment", "<unattend><!-- x </unattend>" },
        { "unterminated cdata", "<unattend><![CDATA[ x </unattend>" },
        { "xml declaration late", "<unattend/><?xml version=\"1.0\"?>" },
        { "control character", "<unattend>\x01</unattend>" },
        { "non-ASCII name", "<unattend><\xC3\xA9/></unattend>" },
    };
    PSTR Inf;
    PCSTR Error;
    ULONG i, Depth;
    PCHAR Big;
    ULONG Size;
    NTSTATUS Status;

    for (i = 0; i < RTL_NUMBER_OF(Bad); ++i)
    {
        Status = TranslateStr(Bad[i].Xml, &Inf, &Error);
        ok(!NT_SUCCESS(Status) && !Inf, "'%s' is accepted\n", Bad[i].Name);
        ok(Error[0] != 0, "'%s' is refused without a message\n", Bad[i].Name);
        if (Inf)
            AutounattendFree(Inf);
    }
    Status = TranslateStr(Bad[0].Xml, &Inf, &Error);
    ok(strstr(Error, "empty") != NULL, "the message for an empty file is '%s'\n", Error);

    /* bounds */
    Big = malloc(1024 * 1024 + 64);
    ok(Big != NULL, "no memory\n");
    if (!Big)
        return;

    /* nesting 32 deep is the limit */
    Size = 0;
    for (Depth = 0; Depth < 33; ++Depth)
        Size += sprintf(Big + Size, "<e>");
    for (Depth = 0; Depth < 33; ++Depth)
        Size += sprintf(Big + Size, "</e>");
    Status = Translate(Big, Size, "amd64", &Inf, &Error);
    ok(!NT_SUCCESS(Status) && strstr(Error, "deeper") != NULL, "33 levels are not refused: %s\n", Error);

    /* a very long attribute value */
    Size = sprintf(Big, "<unattend a=\"");
    memset(Big + Size, 'x', 5000);
    Size += 5000;
    Size += sprintf(Big + Size, "\"/>");
    Status = Translate(Big, Size, "amd64", &Inf, &Error);
    ok(!NT_SUCCESS(Status), "a 5000 byte attribute value is accepted\n");

    /* a very long text */
    Size = sprintf(Big, "<unattend><a>");
    memset(Big + Size, 'y', 9000);
    Size += 9000;
    Size += sprintf(Big + Size, "</a></unattend>");
    Status = Translate(Big, Size, "amd64", &Inf, &Error);
    ok(!NT_SUCCESS(Status), "a 9000 byte text is accepted\n");

    /* too many elements */
    Size = sprintf(Big, "<unattend>");
    for (i = 0; i < 4200; ++i)
        Size += sprintf(Big + Size, "<a/>");
    Size += sprintf(Big + Size, "</unattend>");
    Status = Translate(Big, Size, "amd64", &Inf, &Error);
    ok(!NT_SUCCESS(Status) && strstr(Error, "4096") != NULL, "4200 elements are not refused: %s\n", Error);

    /* a file over 1 MB */
    memset(Big, ' ', 1024 * 1024 + 8);
    Status = Translate(Big, 1024 * 1024 + 8, "amd64", &Inf, &Error);
    ok(!NT_SUCCESS(Status), "a file over 1 MB is accepted\n");
    free(Big);
}

static VOID
TestValues(VOID)
{
    PSTR Inf;
    PCSTR Error;
    NTSTATUS Status;

    /* a file with only ignored elements: valid, enables nothing but the signature */
    Status = TranslateStr("<unattend><settings pass=\"oobeSystem\"><component name=\"Microsoft-Windows-Foo\"><Bar>1</Bar></component></settings></unattend>", &Inf, &Error);
    ok(NT_SUCCESS(Status), "a file with only unknown elements is refused: %s\n", Error);
    if (NT_SUCCESS(Status))
    {
        CheckHas(Inf, "[Unattend]", "ignored-only file");
        CheckHasNot(Inf, "ComputerName", "ignored-only file");
        ok(strstr(LogText, "ignored settings[oobeSystem]/component[Microsoft-Windows-Foo]/Bar") != NULL, "the ignored Bar is not named:\n%s\n", LogText);
        AutounattendFree(Inf);
    }

    /* CDATA and character references in a value */
    Status = TranslateStr("<unattend><settings pass=\"specialize\"><component name=\"Microsoft-Windows-Shell-Setup\">"
                          "<ComputerName><![CDATA[PC&01]]></ComputerName><RegisteredOwner>A&amp;B &#x41;&#66;</RegisteredOwner>"
                          "</component></settings></unattend>", &Inf, &Error);
    ok(NT_SUCCESS(Status), "CDATA sample refused: %s\n", Error);
    if (NT_SUCCESS(Status))
    {
        CheckHas(Inf, "ComputerName = \"PC&01\"", "CDATA");
        CheckHas(Inf, "FullName = \"A&B AB\"", "entities");
        AutounattendFree(Inf);
    }

    /* a value that cannot be passed on is logged, the rest is used; an encoded password is decoded, never logged */
    Status = TranslateStr("<unattend><settings pass=\"oobeSystem\"><component name=\"Microsoft-Windows-Shell-Setup\">"
                          "<ComputerName>Caf\xC3\xA9</ComputerName><RegisteredOrganization>Say \"x\"</RegisteredOrganization>"
                          "<UserAccounts><AdministratorPassword><Value>UAB3AC0AVABlAHMAdAAtADkAQQBkAG0AaQBuAGkAcwB0AHIAYQB0AG8AcgBQAGEAcwBzAHcAbwByAGQA</Value><PlainText>false</PlainText></AdministratorPassword></UserAccounts>"
                          "</component></settings></unattend>", &Inf, &Error);
    ok(NT_SUCCESS(Status), "bad value sample refused: %s\n", Error);
    if (NT_SUCCESS(Status))
    {
        CheckHasNot(Inf, "ComputerName", "non-ASCII computer name");
        CheckHasNot(Inf, "OrgName", "organization with a quote");
        CheckHas(Inf, "AdminPassword = \"Pw-Test-9\"", "decoded password");
        ok(strstr(LogText, "Pw-Test-9") == NULL, "a decoded password is in the log\n");
        ok(strstr(LogText, "not used") != NULL, "no line says that a value was not used:\n%s\n", LogText);
        AutounattendFree(Inf);
    }
}

START_TEST(AutounattendParse)
{
    TestMapping();
    TestEncodings();
    TestMalformed();
    TestValues();
}
