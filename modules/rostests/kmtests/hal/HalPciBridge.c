/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Command register of the PCI-to-PCI bridges
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <kmt_test.h>

START_TEST(HalPciBridge)
{
    PCI_COMMON_CONFIG Config;
    PCI_SLOT_NUMBER Slot;
    ULONG Bus, Device, Function, Size, Bridges = 0;

    for (Bus = 0; Bus < 256; Bus++)
    {
        for (Device = 0; Device < PCI_MAX_DEVICES; Device++)
        {
            for (Function = 0; Function < PCI_MAX_FUNCTION; Function++)
            {
                Slot.u.AsULONG = 0;
                Slot.u.bits.DeviceNumber = Device;
                Slot.u.bits.FunctionNumber = Function;
                RtlFillMemory(&Config, sizeof(Config), 0xFF);
                Size = HalGetBusData(PCIConfiguration, Bus, Slot.u.AsULONG, &Config, PCI_COMMON_HDR_LENGTH);
                if (Size < PCI_COMMON_HDR_LENGTH || Config.VendorID == PCI_INVALID_VENDORID)
                {
                    if (Function == 0)
                        break;
                    continue;
                }

                trace("%02lx:%02lx.%lu %04x:%04x class %02x%02x header %02x command %04x\n",
                      Bus, Device, Function, Config.VendorID, Config.DeviceID,
                      Config.BaseClass, Config.SubClass, Config.HeaderType, Config.Command);

                if (PCI_CONFIGURATION_TYPE(&Config) == PCI_BRIDGE_TYPE &&
                    Config.BaseClass == PCI_CLASS_BRIDGE_DEV)
                {
                    /* Without it, nothing behind the bridge can use DMA or messages */
                    ok(Config.Command & PCI_ENABLE_BUS_MASTER,
                       "Bridge %02lx:%02lx.%lu is no bus master (command 0x%04x)\n",
                       Bus, Device, Function, Config.Command);
                    Bridges++;
                }

                if (Function == 0 && !PCI_MULTIFUNCTION_DEVICE(&Config))
                    break;
            }
        }
    }

    skip(Bridges != 0, "No PCI-to-PCI bridge\n");
}
