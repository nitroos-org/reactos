/* SPDX-License-Identifier: MIT */
/*
 * PROJECT:     ReactOS Intel Graphics Mode-Setting Miniport Driver
 * PURPOSE:     Display registers of generation 9 Intel graphics
 * COPYRIGHT:   Copyright 2003 Tungsten Graphics, Inc., Cedar Park, Texas.
 *              Copyright (c) 2006 Dave Airlie, Copyright (c) 2006-2024 Intel Corporation
 *              Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Origin: Linux 6.12.63, drivers/gpu/drm/i915: i915_reg.h, intel_pch.h (soc),
 * display/intel_gmbus_regs.h, display/intel_cursor_regs.h, display/intel_fbc_regs.h,
 * display/intel_color_regs.h, display/skl_universal_plane_regs.h,
 * display/skl_watermark_regs.h,
 * gt/intel_gt_regs.h and include/drm/intel/i915_drm.h. Only what this driver uses.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

#pragma once

#define IGFX_MMIO_SIZE              0x200000    /* The register part of BAR 0 */
#define IGFX_GTT_OFFSET             0x800000    /* The translation table in BAR 0 */
#define IGFX_BAR0_SIZE              0x1000000

/* PCI configuration space of the graphics device */
#define PCI_GMCH_CTRL               0x50
#define  GMCH_GGMS(x)               (((x) >> 6) & 3)
#define  GMCH_GMS(x)                (((x) >> 8) & 0xFF)
#define PCI_BSM                     0x5C
#define  BSM_MASK                   0xFFF00000

/* Platform controller hub: device id of bus 0, device 31, function 0 */
#define PCH_DEVICE_ID_MASK          0xFF80
#define PCH_SPT_DEVICE_ID_TYPE      0xA100
#define PCH_KBP_DEVICE_ID_TYPE      0xA280
#define PCH_CNP_DEVICE_ID_TYPE      0xA300

/* Power, clocks, display buffer */
#define PWR_WELL_CTL1               0x45400
#define  PWR_WELL_STATE(idx)        (1UL << ((idx) * 2))
#define  PW_IDX_DDI(port)           ((port) + 1)    /* Port B, C, D */
#define  PW_IDX_PW_1                14
#define  PW_IDX_PW_2                15
#define DBUF_CTL                    0x45008
#define  DBUF_POWER_STATE           (1UL << 30)
#define CDCLK_CTL                   0x46000
#define  CDCLK_FREQ_SEL(x)          (((x) >> 26) & 3)
#define LCPLL1_CTL                  0x46010
#define  LCPLL_PLL_ENABLE           (1UL << 31)
#define  LCPLL_PLL_LOCK             (1UL << 30)
#define LCPLL2_CTL                  0x46014     /* DPLL 1 */
#define WRPLL_CTL1                  0x46040     /* DPLL 2 */
#define WRPLL_CTL2                  0x46060     /* DPLL 3 */
#define DPLL_CFGCR1(pll)            (0x6C040 + ((pll) - 1) * 8)
#define  DPLL_CFGCR1_FREQ_ENABLE    (1UL << 31)
#define  DPLL_CFGCR1_DCO_FRACTION(x) ((ULONG)(x) << 9)
#define DPLL_CFGCR2(pll)            (0x6C044 + ((pll) - 1) * 8)
#define  DPLL_CFGCR2_QDIV_RATIO(x)  ((ULONG)(x) << 8)
#define  DPLL_CFGCR2_QDIV_MODE(x)   ((ULONG)(x) << 7)
#define  DPLL_CFGCR2_KDIV(x)        ((ULONG)(x) << 5)
#define  DPLL_CFGCR2_PDIV(x)        ((ULONG)(x) << 2)
#define DPLL_CTRL1                  0x6C058
#define  DPLL_CTRL1_SHIFT(pll)      ((pll) * 6)
#define  DPLL_CTRL1_MASK            0x3F
#define  DPLL_CTRL1_OVERRIDE        (1UL << 0)
#define  DPLL_CTRL1_LINK_RATE(x)    (((x) >> 1) & 7)
#define  DPLL_CTRL1_HDMI_MODE       (1UL << 5)
#define DPLL_CTRL2                  0x6C05C
#define  DPLL_CTRL2_DDI_CLK_OFF(port)       (1UL << ((port) + 15))
#define  DPLL_CTRL2_DDI_CLK_SEL_SHIFT(port) ((port) * 3 + 1)
#define  DPLL_CTRL2_DDI_CLK_SEL_MASK(port)  (3UL << ((port) * 3 + 1))
#define  DPLL_CTRL2_DDI_SEL_OVERRIDE(port)  (1UL << ((port) * 3))
#define DPLL_STATUS                 0x6C060
#define  DPLL_LOCK(pll)             (1UL << ((pll) * 8))

/* Transcoder */
#define TRANS(base, pipe)           ((base) + (pipe) * 0x1000)
#define TRANS_HTOTAL                0x60000     /* HTOTAL HBLANK HSYNC VTOTAL VBLANK VSYNC */
#define PIPESRC                     0x6001C
#define TRANS_VSYNCSHIFT            0x60028
#define TRANS_MULT                  0x6002C
#define VIDEO_DIP_CTL               0x60200
#define  VIDEO_DIP_ENABLE_VSC       (1UL << 20)
#define  VIDEO_DIP_ENABLE_GCP       (1UL << 16)
#define  VIDEO_DIP_ENABLE_AVI       (1UL << 12)
#define  VIDEO_DIP_ENABLE_VS        (1UL << 8)
#define  VIDEO_DIP_ENABLE_GMP       (1UL << 4)
#define  VIDEO_DIP_ENABLE_SPD       (1UL << 0)
#define  VIDEO_DIP_ENABLE_ALL       (VIDEO_DIP_ENABLE_VSC | VIDEO_DIP_ENABLE_GCP | VIDEO_DIP_ENABLE_AVI | \
                                     VIDEO_DIP_ENABLE_VS | VIDEO_DIP_ENABLE_GMP | VIDEO_DIP_ENABLE_SPD)
#define VIDEO_DIP_AVI_DATA          0x60220
#define VIDEO_DIP_VS_DATA           0x60260
#define  VIDEO_DIP_DATA_DWORDS      8
#define TRANS_DDI_FUNC_CTL          0x60400
#define  TRANS_DDI_FUNC_ENABLE      (1UL << 31)
#define  TRANS_DDI_PORT_MASK        (7UL << 28)
#define  TRANS_DDI_PORT(x)          (((x) >> 28) & 7)
#define  TRANS_DDI_SELECT_PORT(x)   ((ULONG)(x) << 28)
#define  TRANS_DDI_MODE_MASK        (7UL << 24)
#define  TRANS_DDI_MODE_HDMI        (0UL << 24)
#define  TRANS_DDI_MODE_DVI         (1UL << 24)
#define  TRANS_DDI_BPC_MASK         (7UL << 20)
#define  TRANS_DDI_PVSYNC           (1UL << 17)
#define  TRANS_DDI_PHSYNC           (1UL << 16)
#define TRANSCONF                   0x70008
#define TRANSCONF_EDP               0x7F008
#define  TRANSCONF_ENABLE           (1UL << 31)
#define  TRANSCONF_STATE_ENABLE     (1UL << 30)
#define TRANS_CLK_SEL(pipe)         (0x46140 + (pipe) * 4)
#define  TRANS_CLK_SEL_PORT(port)   ((ULONG)((port) + 1) << 29)
#define CHICKEN_TRANS_BY_PORT(port) (0x420C0 + ((port) - 1) * 4)    /* Port B, C, D */
#define  DDI_TRAINING_OVERRIDE_ENABLE   (1UL << 19)
#define  DDI_TRAINING_OVERRIDE_VALUE    (1UL << 18)

/* Port */
#define DDI_BUF_CTL(port)           (0x64000 + (port) * 0x100)
#define  DDI_BUF_CTL_ENABLE         (1UL << 31)
#define  DDI_BUF_IS_IDLE            (1UL << 7)

/* Pipe */
#define PIPEDSL                     0x70000
#define PIPE_MISC                   0x70030
#define PIPE_FRMCOUNT               0x70040
#define PIPE_CSC(pipe)              (0x49010 + (pipe) * 0x100)
#define  PIPE_CSC_MODE              6
#define  PIPE_CSC_REGISTERS         15      /* Coefficients, mode at 6, offsets before at 8, offsets behind from 12 */
#define  PIPE_CSC_COEFF_LIMITED     ((235UL - 16) << 4)
#define  PIPE_CSC_POSTOFF_LIMITED   (16UL << 4)
#define WM_LINETIME(pipe)           (0x45270 + (pipe) * 4)
#define DE_PIPE_IMR(pipe)           (0x44404 + (pipe) * 0x10)
#define DE_PIPE_IIR(pipe)           (0x44408 + (pipe) * 0x10)
#define DE_PIPE_IER(pipe)           (0x4440C + (pipe) * 0x10)
#define  PIPE_FIFO_UNDERRUN         (1UL << 31)
#define PS_WIN_POS(pipe, id)        (0x68170 + (pipe) * 0x800 + (id) * 0x100)
#define PS_WIN_SZ(pipe, id)         (0x68174 + (pipe) * 0x800 + (id) * 0x100)
#define PS_CTRL(pipe, id)           (0x68180 + (pipe) * 0x800 + (id) * 0x100)

/* Cursor */
#define CURCNTR                     0x70080
#define  CURCNTR_MODE_MASK          0x27
#define CURBASE                     0x70084
#define  CURSOR_MAX_BYTES           (256 * 256 * 4)
#define CUR_WM                      0x70140
#define CUR_BUF_CFG                 0x7017C

/* Plane 1; planes 2 and 3 follow at 0x100 */
#define PLANE_CTL                   0x70180
#define  PLANE_CTL_ENABLE           (1UL << 31)
#define  PLANE_CTL_FORMAT_MASK      (0xFUL << 24)
#define  PLANE_CTL_FORMAT_XRGB_8888 (4UL << 24)
#define  PLANE_CTL_PIPE_CSC_ENABLE  (1UL << 23)
#define  PLANE_CTL_ORDER_RGBX       (1UL << 20)
#define  PLANE_CTL_PLANE_GAMMA_DISABLE  (1UL << 13)
#define  PLANE_CTL_TILED_MASK       (7UL << 10)
#define  PLANE_CTL_ROTATE_MASK      3UL
#define PLANE_STRIDE                0x70188
#define  PLANE_STRIDE_MASK          0xFFF
#define PLANE_POS                   0x7018C
#define PLANE_SIZE                  0x70190
#define PLANE_KEYVAL                0x70194
#define PLANE_KEYMSK                0x70198
#define PLANE_SURF                  0x7019C
#define  PLANE_SURF_ADDR_MASK       0xFFFFF000
#define PLANE_KEYMAX                0x701A0
#define PLANE_OFFSET                0x701A4
#define PLANE_SURFLIVE              0x701AC
#define PLANE_AUX_DIST              0x701C0
#define PLANE_AUX_OFFSET            0x701C4
#define PLANE_WM                    0x70240
#define  PLANE_WM_EN                (1UL << 31)
#define  PLANE_WM_LINES(x)          ((ULONG)(x) << 14)
#define  PLANE_WM_MAX_LINES         31
#define PLANE_WM_TRANS              0x70268
#define PLANE_NV12_BUF_CFG          0x70278
#define PLANE_BUF_CFG               0x7027C
#define  PLANE_BUF(start, end)      (((ULONG)(end) << 16) | (start))    /* end is inclusive */
#define WM_LEVELS                   8

/* I2C controller of the hub */
#define SOUTH_DSPCLK_GATE_D         0xC2020
#define  PCH_GMBUSUNIT_CLOCK_GATE_DISABLE   (1UL << 31)
#define GMBUS0                      0xC5100
#define  GMBUS_RATE_100KHZ          (0UL << 8)
#define GMBUS1                      0xC5104
#define  GMBUS_SW_CLR_INT           (1UL << 31)
#define  GMBUS_SW_RDY               (1UL << 30)
#define  GMBUS_CYCLE_WAIT           (1UL << 25)
#define  GMBUS_CYCLE_INDEX          (2UL << 25)
#define  GMBUS_CYCLE_STOP           (4UL << 25)
#define  GMBUS_BYTE_COUNT_SHIFT     16
#define  GMBUS_INDEX_SHIFT          8
#define  GMBUS_ADDR_SHIFT           1
#define  GMBUS_READ                 (1UL << 0)
#define GMBUS2                      0xC5108
#define  GMBUS_HW_WAIT_PHASE        (1UL << 14)
#define  GMBUS_HW_RDY               (1UL << 11)
#define  GMBUS_NAK                  (1UL << 10)
#define  GMBUS_ACTIVE               (1UL << 9)
#define GMBUS3                      0xC510C
#define GMBUS4                      0xC5110

/* Memory */
#define GFX_FLSH_CNTL               0x101008
#define  GFX_FLSH_CNTL_EN           (1UL << 0)
/* Frame buffer compression (pipe A) */
#define DPFC_CB_BASE                0x43200
#define DPFC_CONTROL                0x43208
#define  DPFC_CTL_EN                (1UL << 31)

#define STOLEN_RESERVED             0x1082C0
#define  STOLEN_RESERVED_ENABLE     (1UL << 0)
#define  STOLEN_RESERVED_ADDR_MASK  0xFFF00000
#define GTT_PAGE_PRESENT            1ULL
