// SPDX-License-Identifier: GPL-3.0-or-later
// Laptops that exist only in tests/touchpads.py. pad.aml is this file, translated with: iasl -p pad pad.asl
DefinitionBlock ("", "SSDT", 2, "VECTRA", "PAD", 1)
{
    External (\_SB.PCI0, DeviceObj)
    Scope (\_SB.PCI0)
    {
        Device (I2C1)   // like Intel's: a PCI function, known by its address only
        {
            Name (_ADR, 0x00100000)
            OperationRegion (CFG, PCI_Config, 0x00, 0x50)
            Field (CFG, DWordAcc, NoLock, Preserve)
            {
                Offset (0x04), CMD0, 32, Offset (0x10), BAR0, 32,
                Offset (0x3C), LINE, 8,
                Offset (0x40), KIND, 8, HREG, 8, PWR, 8
            }
            Method (FMCN) { Return (Package () { 0x60, 0xD0, 0x1C }) }
            Device (TPD0)
            {
                Name (_HID, "ELAN0718")
                Name (_CID, "PNP0C50")
                Name (REDY, Zero)
                Method (_INI) { REDY = One }
                Method (_STA) { If (KIND == 1) { Return (0x0F) } Return (Zero) }
                Method (_PS0) { PWR = One }
                Method (_CRS, 0, Serialized)
                {
                    Name (SBFB, ResourceTemplate () { I2cSerialBusV2 (0x15, ControllerInitiated, 400000, AddressingMode7Bit, "\\_SB.PCI0.I2C1") })
                    Name (SBFG, ResourceTemplate () { GpioInt (Level, ActiveLow, ExclusiveAndWake, PullDefault, 0, "\\_SB.PCI0.GPI0") { 0x0B } })
                    Return (ConcatenateResTemplate (SBFB, SBFG))
                }
                Method (_DSM, 4, Serialized)
                {
                    If (Arg0 == ToUUID ("3cdff6f7-4267-4555-ad05-b30a3d8938de"))
                    {
                        If (Arg2 == Zero) { Return (Buffer () { 3 }) }
                        If (Arg2 == One && REDY) { Return (HREG) }
                    }
                    Return (Buffer () { 0 })
                }
            }
        }
        Device (GPI0) { Name (_HID, "INT3455") Name (_STA, 0x0F) }
        Device (PINS)
        {
            Name (_ADR, 0x00120000)
            OperationRegion (CFG, PCI_Config, 0x00, 0x50)
            Field (CFG, DWordAcc, NoLock, Preserve) { Offset (0x04), CMD0, 32, Offset (0x10), BAR0, 32, Offset (0x3C), LINE, 8 }
        }
    }
    Scope (\_SB)
    {
        Device (I2CD)   // like AMD's: at a fixed place
        {
            Name (_HID, "AMDI0010")
            Method (_INI)  // nothing has to switch on the memory of real ones
            {
                \_SB.PCI0.I2C1.CMD0 |= 6
                \_SB.PCI0.PINS.CMD0 |= 6
            }
            Method (_CRS, 0, Serialized)
            {
                Name (B, ResourceTemplate ()
                {
                    IRQ (Level, ActiveLow, Shared, I) { 5 }
                    Memory32Fixed (ReadWrite, 0, 0x1000, M)
                })
                CreateDWordField (B, M._BAS, A)
                CreateWordField (B, I._INT, N)
                A = (\_SB.PCI0.I2C1.BAR0 & 0xFFFFFFF0) + 0x1000
                N = 1 << \_SB.PCI0.I2C1.LINE
                Return (B)
            }
            PowerResource (PADP, 0, 0)
            {
                Method (_STA) { Return (\_SB.PCI0.I2C1.PWR) }
                Method (_ON) { \_SB.PCI0.I2C1.PWR = One }
                Method (_OFF) { \_SB.PCI0.I2C1.PWR = Zero }
            }
            Device (TPD1)
            {
                Name (_HID, "PNP0C50")
                Method (_STA) { If (\_SB.PCI0.I2C1.KIND == 2) { Return (0x0F) } Return (Zero) }
                Method (_PR0) { Return (Package () { PADP }) }
                Name (_CRS, ResourceTemplate ()
                {
                    I2cSerialBusV2 (0x2C, ControllerInitiated, 400000, AddressingMode7Bit, "^^I2CD")
                    GpioInt (Level, ActiveLow, ExclusiveAndWake, PullUp, 0, "\\_SB.GPIO") { 11 }
                })
                Method (_DSM, 4, Serialized) { Return (\_SB.PCI0.I2C1.HREG) }
            }
            Device (TPD2)
            {
                Name (_HID, "HPQ1234")
                Name (_CID, Package () { "SYNA1234", EisaId ("PNP0C50") })
                Method (_STA) { If (\_SB.PCI0.I2C1.KIND == 3) { Return (0x0F) } Return (Zero) }
                Method (_PR0) { Return (Package () { PADP }) }
                Method (_CRS, 0, Serialized)
                {
                    Name (B, ResourceTemplate ()
                    {
                        I2cSerialBusV2 (0x2C, ControllerInitiated, 400000, AddressingMode7Bit, "\\_SB.I2CD")
                        Interrupt (ResourceConsumer, Level, ActiveLow, Exclusive,,, I) { 0 }
                    })
                    CreateDWordField (B, I._INT, N)
                    N = \_SB.PCI0.PINS.LINE
                    Return (B)
                }
            }
        }
        Device (GPIO)
        {
            Name (_HID, "AMDI0030")
            Method (_CRS, 0, Serialized)
            {
                Name (B, ResourceTemplate ()
                {
                    Interrupt (ResourceConsumer, Level, ActiveLow, Shared,,, I) { 0 }
                    Memory32Fixed (ReadWrite, 0, 0x400, M)
                })
                CreateDWordField (B, M._BAS, A)
                CreateDWordField (B, I._INT, N)
                A = \_SB.PCI0.PINS.BAR0 & 0xFFFFFFF0
                N = \_SB.PCI0.PINS.LINE
                Return (B)
            }
        }
    }
}
