/*
 * Copyright © 2021-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "RZA1/oled/oled_low_level.h"
#include "definitions.h"
#include "deluge/drivers/oled/oled.h"

#include "RZA1/compiler/asm/inc/asm.h"
#include "RZA1/gpio/gpio.h"
#include "RZA1/mtu/mtu.h"
#include "RZA1/uart/sio_char.h"
#include "deluge/drivers/dmac/dmac.h"
#include "deluge/drivers/rspi/rspi.h"
#include "deluge/util/cfunctions.h"

#define OLED_CODE_FOR_CV         1
#define SPI_BUS_STALL_TIMEOUT_MS 500

static volatile uint32_t spi_bus_progress = 0;
static uint32_t spi_bus_progress_seen     = 0;
static uint32_t spi_bus_stalled_ticks     = 0;
static uint16_t spi_bus_stall_last_tick   = 0;
// Track in-flight transfers so a transfer cut off by stall recovery can be re-queued.
static uint8_t const* oled_frame_in_flight = NULL;
static bool cv_transfer_in_flight          = false;
static uint32_t cv_word_in_flight          = 0;
// How many times recovery has run since boot.
volatile uint32_t spi_bus_stall_recoveries = 0;

static inline void noteSpiBusProgress(void)
{
    spi_bus_progress++;
}

static inline uint32_t spiSaveAndDisableIRQ(void)
{
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr\n\t"
                     "cpsid i\n\t"
                     : "=r"(cpsr)
                     :
                     : "memory");
    return cpsr;
}

static inline void spiRestoreIRQ(uint32_t cpsr)
{
    __asm__ volatile("msr cpsr_c, %0\n\t" : : "r"(cpsr) : "memory");
}

static void recoverStalledSpiBus(void);
static void checkSpiBusStall(void);

void setupSPIInterrupts()
{

    R_INTC_Disable(INTC_ID_SPRI0 + SPI_CHANNEL_CV * 3);
    R_INTC_RegistIntFunc(INTC_ID_SPRI0 + SPI_CHANNEL_CV * 3, &cvSPITransferComplete);
    R_INTC_SetPriority(INTC_ID_SPRI0 + SPI_CHANNEL_CV * 3, 5);
    R_INTC_Enable(INTC_ID_SPRI0 + SPI_CHANNEL_CV * 3);
}

void enqueueCVMessage(int channel, uint32_t message)
{
    enqueueSPITransfer(OLED_CODE_FOR_CV, (uint8_t const*)message);
}

int oledWaitingForMessage    = 256; // 256 means none.
int oledPendingMessageToSend = 0;   // 0 means none. The purpose of this variable is to ensure thread safety.

uint16_t oledMessageTimeoutTime;

// Call this before you routinely call uartFlushIfNotSending().
void oledRoutine()
{
    checkSpiBusStall();

    if (oledPendingMessageToSend)
    {
        oledWaitingForMessage    = oledPendingMessageToSend; // We'll wait to hear back from the PIC.
        oledPendingMessageToSend = 0;
        noteSpiBusProgress();
sendMessageToPIC:
        oledMessageTimeoutTime = *TCNT[TIMER_SYSTEM_SLOW] + msToSlowTimerCount(50);
        bufferPICUart(oledWaitingForMessage);
    }

    else if (oledWaitingForMessage != 256)
    {
        int16_t howLate = *TCNT[TIMER_SYSTEM_SLOW] - oledMessageTimeoutTime;
        if (howLate >= 0)
        {
            // oledLowLevelTimerCallback(); // No need to actually set the delay timer - we've already waited for ages -
            // any further delay would be pointless.
            goto sendMessageToPIC;
        }
    }
}

void oledSelectingComplete()
{
    oledWaitingForMessage                   = 256;
    RSPI(SPI_CHANNEL_OLED_MAIN).SPDCR       = 0x20u;              // 8-bit
    RSPI(SPI_CHANNEL_OLED_MAIN).SPCMD0      = 0b0000011100000010; // 8-bit
    RSPI(SPI_CHANNEL_OLED_MAIN).SPBFCR.BYTE = 0b01100000;         // 0b00100000;
    // DMACn(OLED_SPI_DMA_CHANNEL).CHCFG_n = 0b00000000001000000000001001101000 | (OLED_SPI_DMA_CHANNEL & 7);

    oled_frame_in_flight = spiTransferQueue[spiTransferQueueReadPos].dataAddress;
    noteSpiBusProgress();

    int transferSize                   = (OLED_MAIN_HEIGHT_PIXELS >> 3) * OLED_MAIN_WIDTH_PIXELS;
    DMACn(OLED_SPI_DMA_CHANNEL).N0TB_n = transferSize; // TODO: only do this once?
    uint32_t dataAddress               = (uint32_t)oled_frame_in_flight;
    DMACn(OLED_SPI_DMA_CHANNEL).N0SA_n = dataAddress;
    spiTransferQueueReadPos            = (spiTransferQueueReadPos + 1) & (SPI_TRANSFER_QUEUE_SIZE - 1);
    v7_dma_flush_range(dataAddress, dataAddress + transferSize);
    DMACn(OLED_SPI_DMA_CHANNEL).CHCTRL_n |=
        DMAC_CHCTRL_0S_CLRTC | DMAC_CHCTRL_0S_SETEN; // ---- Enable DMA Transfer and clear TC bit ----
}

int spiDestinationSendingTo;

void sendCVTransfer()
{
    setOutputState(6, 1, false); // Select CV DAC

    RSPI(SPI_CHANNEL_OLED_MAIN).SPDCR  = 0x60u;              // 32-bit
    RSPI(SPI_CHANNEL_OLED_MAIN).SPCMD0 = 0b0000001100000010; // 32-bit
    RSPI(SPI_CHANNEL_OLED_MAIN).SPBFCR.BYTE =
        0b00110010; // 0b11110010;//0b01100010;//0b00100010; // Now we do *not* reset the RX buffer.

    RSPI(SPI_CHANNEL_OLED_MAIN).SPCR |= 1 << 7; // Receive interrupt enable

    uint32_t message      = (uint32_t)spiTransferQueue[spiTransferQueueReadPos].dataAddress;
    cv_word_in_flight     = message;
    cv_transfer_in_flight = true;
    noteSpiBusProgress();

    spiTransferQueueReadPos =
        (spiTransferQueueReadPos + 1)
        & (SPI_TRANSFER_QUEUE_SIZE - 1); // Must do this before actually sending SPI, cos the interrupt could come
                                         // before we do this otherwise. True story.

    RSPI(SPI_CHANNEL_CV).SPDR.LONG = message;
}

void initiateSelectingOled()
{
    oledPendingMessageToSend = 248;

    // Actual queue position gets moved along in oledSelectingComplete() when that gets called.
}

void sendSPITransferFromQueue()
{

    spiTransferQueueCurrentlySending = true;

    spiDestinationSendingTo = spiTransferQueue[spiTransferQueueReadPos].destinationId;

    // If it's OLED data...
    if (spiDestinationSendingTo == 0)
    {
        initiateSelectingOled();
    }

    // Or if it's CV...
    else
    {
        sendCVTransfer();
    }
}

void oledTransferComplete(uint32_t int_sense)
{
    oled_frame_in_flight = NULL;
    noteSpiBusProgress();

    // If anything else to send, and it's to the OLED again, then just go ahead.
    if (spiTransferQueueWritePos != spiTransferQueueReadPos
        && spiTransferQueue[spiTransferQueueReadPos].destinationId == 0)
    {
        oledSelectingComplete();
    }

    // Otherwise, deselect OLED. And when that's finished, we might send some more if there is more.
    else
    {
        oledPendingMessageToSend = 249;
    }
}

void cvSPITransferComplete(uint32_t sense)
{

    RSPI(SPI_CHANNEL_OLED_MAIN).SPCR &= ~(1 << 7); // Receive interrupt disable
    cv_transfer_in_flight = false;
    noteSpiBusProgress();

    setOutputState(6, 1,
        true); // Deselect CV DAC. We do it here, nice and early, since we might be re-selecting it very soon in
               // sendCVTransfer(),
    // and a real pulse does need to be sent. This should be safe - I even tried only deselecting it in the instruction
    // preceding the re-selection, and it did work.

    RSPI(SPI_CHANNEL_OLED_MAIN).SPBFCR.BYTE |=
        1 << 6; // Reset RX buffer. Slightly weird that we have to do it here, after the transfer? Or not weird?

    // If anything else to send, and it's to the CV DAC again, then just go ahead.
    if (spiTransferQueueWritePos != spiTransferQueueReadPos
        && spiTransferQueue[spiTransferQueueReadPos].destinationId == OLED_CODE_FOR_CV)
    {
        sendCVTransfer();
    }

    // Otherwise...
    else
    {
        // And, if there's some OLED data waiting to send, do that.
        if (spiTransferQueueWritePos != spiTransferQueueReadPos)
        {
            spiDestinationSendingTo = 0;
            initiateSelectingOled();
        }

        // Otherwise, we're all done.
        else
        {
            spiTransferQueueCurrentlySending = false;
        }
    }
}

void oledDeselectionComplete()
{
    noteSpiBusProgress();
    oledWaitingForMessage            = 256;
    spiTransferQueueCurrentlySending = false;

    // There might be something more to send now...
    if (spiTransferQueueWritePos != spiTransferQueueReadPos)
    {
        sendSPITransferFromQueue();
    }
}

void oledLowLevelTimerCallback()
{
    if (oledWaitingForMessage == 248)
        oledSelectingComplete();
    else
        oledDeselectionComplete();
}

// Runs from oledRoutine(). Counts slow-timer ticks during which the bus is busy and nothing
// has completed. Accumulating deltas stays correct across 16-bit timer wraps.
static void checkSpiBusStall(void)
{
    uint16_t now            = *TCNT[TIMER_SYSTEM_SLOW];
    uint16_t delta          = now - spi_bus_stall_last_tick;
    spi_bus_stall_last_tick = now;

    uint32_t progress = spi_bus_progress;
    if (!spiTransferQueueCurrentlySending || progress != spi_bus_progress_seen)
    {
        spi_bus_progress_seen = progress;
        spi_bus_stalled_ticks = 0;
        return;
    }

    spi_bus_stalled_ticks += delta;
    if (spi_bus_stalled_ticks < msToSlowTimerCount(SPI_BUS_STALL_TIMEOUT_MS))
    {
        return;
    }
    spi_bus_stalled_ticks = 0;

    uint32_t cpsr = spiSaveAndDisableIRQ();
    // Re-check under lock: a completion interrupt may have landed just now.
    if (spiTransferQueueCurrentlySending && spi_bus_progress == spi_bus_progress_seen)
    {
        recoverStalledSpiBus();
    }
    spiRestoreIRQ(cpsr);
}

// Puts the shared OLED/CV SPI bus back into a known state after a stall, then restarts it with a
// PIC DESELECT handshake. When that completes, oledDeselectionComplete() drains any queued items.
// Called with IRQs masked.
static void recoverStalledSpiBus(void)
{
    spi_bus_stall_recoveries++;

    // Stop any OLED DMA and clear its TC flag so a late completion cannot advance the new state.
    DMACn(OLED_SPI_DMA_CHANNEL).CHCTRL_n |= DMAC0_CHCTRL_n_CLREN | DMAC_CHCTRL_0S_SWRST | DMAC_CHCTRL_0S_CLRTC;
    DMACn(OLED_SPI_DMA_CHANNEL).N0DA_n = (uint32_t)&RSPI(SPI_CHANNEL_OLED_MAIN).SPDR.BYTE.LL;

    // Stop any CV transfer: disable receive interrupt, deselect DAC, reset RSPI TX/RX buffers.
    RSPI(SPI_CHANNEL_OLED_MAIN).SPCR &= ~(1 << 7);
    setOutputState(6, 1, true);
    RSPI(SPI_CHANNEL_OLED_MAIN).SPBFCR.BYTE |= (1 << 7) | (1 << 6);

    // Re-queue a CV word that never completed if there is room in the queue.
    if (cv_transfer_in_flight)
    {
        uint8_t nextWritePos = (spiTransferQueueWritePos + 1) & (SPI_TRANSFER_QUEUE_SIZE - 1);
        if (nextWritePos != spiTransferQueueReadPos)
        {
            spiTransferQueue[spiTransferQueueWritePos].destinationId = OLED_CODE_FOR_CV;
            spiTransferQueue[spiTransferQueueWritePos].dataAddress   = (uint8_t const*)cv_word_in_flight;
            spiTransferQueueWritePos                                 = nextWritePos;
        }
        cv_transfer_in_flight = false;
    }

    // Re-queue an OLED frame cut off mid-transfer unless another transfer is already queued.
    if (oled_frame_in_flight != NULL && spiTransferQueueWritePos == spiTransferQueueReadPos)
    {
        spiTransferQueue[spiTransferQueueWritePos].destinationId = 0;
        spiTransferQueue[spiTransferQueueWritePos].dataAddress   = oled_frame_in_flight;
        spiTransferQueueWritePos                                 = (spiTransferQueueWritePos + 1) & (SPI_TRANSFER_QUEUE_SIZE - 1);
    }
    oled_frame_in_flight = NULL;

    // Restart with a PIC DESELECT handshake; oledRoutine() sends it straight away.
    oledWaitingForMessage            = 256;
    oledPendingMessageToSend         = 249;
    spiDestinationSendingTo          = 0;
    spiTransferQueueCurrentlySending = true;
    noteSpiBusProgress();
    spi_bus_progress_seen = spi_bus_progress;
}
