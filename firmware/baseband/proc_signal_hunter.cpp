/*
 * Copyright (C) 2026 Matej Sochan
 *
 * This file is part of PortaPack.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */

#include "proc_signal_hunter.hpp"
#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"
#include "dsp_fir_taps.hpp"

void SignalHunterProcessor::configure() {
    configured.store(false, std::memory_order_release);
    decim_0.configure(taps_200k_decim_0.taps);

    window_idx = 0;
    window_sum = 0;
    for (auto& v : window_buf) v = 0;

    reset_hunt_state();
    configured.store(true, std::memory_order_release);
}

void SignalHunterProcessor::reset_hunt_state() {
    iq_ring_idx = 0;
    for (auto& v : iq_ring) v = complex16_t{0, 0};
    hangtime_counter = 0;
    hunt_state = HuntState::IDLE;
    flush_pending = false;
}

void SignalHunterProcessor::execute(const buffer_c8_t& buffer) {
    if (!configured.load(std::memory_order_acquire)) return;

    // Process stream closure.
    // Deferred teardown ensures exclusive mutation of the hunt state by the BasebandThread,
    // preventing data races with on_message().
    std::unique_ptr<StreamInput> old_stream{};
    chSysLock();
    if (stream_close_requested.exchange(false, std::memory_order_acq_rel)) {
        old_stream.swap(stream);
        reset_hunt_state();
    }
    chSysUnlock();
    old_stream.reset();

    // Keep the stream active until M0 explicitly closes it.
    StreamInput* const active_stream = stream.get();
    if (!hunting.load(std::memory_order_acquire) && !active_stream) return;

    const auto out = decim_0.execute(buffer, dst_buffer);
    feed_channel_stats(out);

    // Pre-roll flush: first execute() call after CaptureConfigMessage creates stream.
    if (flush_pending.load(std::memory_order_acquire) && stream_active.load(std::memory_order_acquire) && active_stream) {
        // Write ring buffer from oldest to newest sample (2 chunks due to wrap-around)
        size_t first = IQ_RING_SAMPLES - flush_start_idx;
        active_stream->write(&iq_ring[flush_start_idx], first * sizeof(complex16_t));
        if (flush_start_idx > 0)
            active_stream->write(&iq_ring[0], flush_start_idx * sizeof(complex16_t));
        flush_pending.store(false, std::memory_order_release);
    }

    const uint32_t threshold = energy_threshold.load(std::memory_order_relaxed);
    for (size_t i = 0; i < out.count; i++) {
        auto s = out.p[i];

        iq_ring[iq_ring_idx] = s;
        iq_ring_idx = (iq_ring_idx + 1) % IQ_RING_SAMPLES;

        uint32_t energy = ((int32_t)s.real() * s.real() + (int32_t)s.imag() * s.imag()) >> 16;
        window_sum -= window_buf[window_idx];
        window_buf[window_idx] = energy;
        window_sum += energy;
        window_idx = (window_idx + 1) % WINDOW_SIZE;

        uint32_t avg = window_sum / WINDOW_SIZE;

        switch (hunt_state.load(std::memory_order_acquire)) {
            case HuntState::IDLE:
                // Only trigger new recordings if we are actively hunting.
                // Prevents a stray trigger from starting a new capture right after manual STOP.
                if (hunting.load(std::memory_order_acquire) && (avg > threshold)) {
                    HunterTriggerMessage msg{};
                    msg.energy = avg;
                    shared_memory.application_queue.push(msg);
                    hunt_state.store(HuntState::AWAITING_STREAM, std::memory_order_release);
                }
                break;

            case HuntState::AWAITING_STREAM:
                break;

            case HuntState::RECORDING:
                if (avg < threshold) {
                    hangtime_counter = hangtime_samples_limit.load(std::memory_order_relaxed);
                    hunt_state.store(HuntState::HANGTIME, std::memory_order_release);
                }
                break;

            case HuntState::HANGTIME:
                if (avg > threshold) {
                    hunt_state.store(HuntState::RECORDING, std::memory_order_release);
                } else if (--hangtime_counter == 0) {
                    HunterStopMessage stop_msg{};
                    shared_memory.application_queue.push(stop_msg);
                    hunt_state.store(HuntState::AWAITING_CLOSE, std::memory_order_release);
                }
                break;

            case HuntState::AWAITING_CLOSE:
                // Do not transition to IDLE by ourselves — wait for CaptureConfigMessage(nullptr)
                // which arrives via BasebandCapture destructor after CaptureThread is destroyed.
                break;
        }
    }

    // Continue writing until M0 closes the stream, including in AWAITING_CLOSE.
    if (stream_active.load(std::memory_order_acquire) && active_stream) {
        active_stream->write(out.p, sizeof(complex16_t) * out.count);
    }
}

void SignalHunterProcessor::on_message(const Message* const message) {
    switch (message->id) {
        case Message::ID::HunterConfig: {
            const auto& m = *reinterpret_cast<const HunterConfigMessage*>(message);
            energy_threshold.store(m.energy_threshold, std::memory_order_relaxed);

            // Convert hangtime to post-decimation samples:
            // 1 ms = 250 samples @ 250 kHz post-decimation rate (from 2 MHz baseband / 8x decimator)
            // This dynamic hangtime allows configurable silence tolerance (e.g., 500 ms)
            uint32_t limit = m.hangtime_ms * 250;

            // Addresses "WHAT-IF" integer underflow
            if (limit == 0) {
                limit = 1;
            }
            hangtime_samples_limit.store(limit, std::memory_order_relaxed);

            if (!configured.load(std::memory_order_acquire)) configure();

            // Stream teardown is handled by CaptureConfig(nullptr).
            hunting.store(m.start, std::memory_order_release);
            break;
        }

        case Message::ID::CaptureConfig: {
            const auto& m = *reinterpret_cast<const CaptureConfigMessage*>(message);

            if (m.config) {
                // Synchronous allocation guarantees validity of m.config pointer
                // (must not be deferred into execute(), see prior HardFault).
                auto new_stream = std::make_unique<StreamInput>(m.config);
                chSysLock();
                stream.swap(new_stream);
                stream_close_requested.store(false, std::memory_order_release);
                flush_start_idx = iq_ring_idx;  // Snapshot: current write position
                flush_pending.store(true, std::memory_order_release);
                stream_active.store(true, std::memory_order_release);
                hunt_state.store(HuntState::RECORDING, std::memory_order_release);
                chSysUnlock();
            } else {
                // This is the ONLY safe place to initiate stream teardown —
                // it arrives after M0's CaptureThread has already fully drained
                // and exited, so it's safe for execute() to reset() the stream.
                stream_active.store(false, std::memory_order_release);
                stream_close_requested.store(true, std::memory_order_release);
            }

            break;
        }

        default:
            break;
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<SignalHunterProcessor>()};
    event_dispatcher.run();
    return 0;
}
