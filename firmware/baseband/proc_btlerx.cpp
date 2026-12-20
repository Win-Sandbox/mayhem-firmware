/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
 * Copyright (C) 2020 Shao
 * Copyright (C) 2023 TJ Baginski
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

#include "proc_btlerx.hpp"
#include "portapack_shared_memory.hpp"

#include "event_m4.hpp"
#include "audio_dma.hpp"

// For SAMPLE_PER_SYMBOL == 1, atan2f(dQ, dI) > 0 is mathematically identical
// to dQ > 0 (imag(s1 * conj(s0)) > 0), avoiding 1 Msps libm atan2f calls.
inline bool BTLERxProcessor::demod_bit(const complex16_t& sample0, const complex16_t& sample1) {
    const int32_t dQ = static_cast<int32_t>(sample1.imag()) * sample0.real() -
                       static_cast<int32_t>(sample1.real()) * sample0.imag();
    return dQ > 0;
}

inline uint32_t BTLERxProcessor::crc_init_reorder(uint32_t crc_init) {
    int i;
    uint32_t crc_init_tmp, crc_init_input, crc_init_input_tmp;

    crc_init_input_tmp = crc_init;
    crc_init_input = 0;

    crc_init_input = crc_init_input_tmp & 0xFF;

    crc_init_input_tmp = (crc_init_input_tmp >> 8);
    crc_init_input = ((crc_init_input << 8) | (crc_init_input_tmp & 0xFF));

    crc_init_input_tmp = (crc_init_input_tmp >> 8);
    crc_init_input = ((crc_init_input << 8) | (crc_init_input_tmp & 0xFF));

    crc_init_input = (crc_init_input << 1);
    crc_init_tmp = 0;

    for (i = 0; i < 24; i++) {
        crc_init_input = (crc_init_input >> 1);
        crc_init_tmp = ((crc_init_tmp << 1) | (crc_init_input & 0x01));
    }

    return (crc_init_tmp);
}

inline uint_fast32_t BTLERxProcessor::crc_update(uint_fast32_t crc, const void* data, size_t data_len) {
    const unsigned char* d = (const unsigned char*)data;
    unsigned int tbl_idx;

    while (data_len--) {
        tbl_idx = (crc ^ *d) & 0xff;
        crc = (crc_table[tbl_idx] ^ (crc >> 8)) & 0xffffff;

        d++;
    }

    return crc & 0xffffff;
}

inline uint_fast32_t BTLERxProcessor::crc24_byte(uint8_t* byte_in, int num_byte, uint32_t init_hex) {
    uint_fast32_t crc = init_hex;

    crc = crc_update(crc, byte_in, num_byte);

    return (crc);
}

inline bool BTLERxProcessor::crc_check(uint8_t* tmp_byte, int body_len, uint32_t crc_init) {
    int crc24_checksum;

    crc24_checksum = crc24_byte(tmp_byte, body_len, crc_init);  // 0x555555 --> 0xaaaaaa. maybe because byte order
    checksumReceived = 0;
    checksumReceived = ((checksumReceived << 8) | tmp_byte[body_len + 2]);
    checksumReceived = ((checksumReceived << 8) | tmp_byte[body_len + 1]);
    checksumReceived = ((checksumReceived << 8) | tmp_byte[body_len + 0]);

    return (crc24_checksum != checksumReceived);
}

inline void BTLERxProcessor::scramble_byte(uint8_t* byte_in, int num_byte, const uint8_t* scramble_table_byte, uint8_t* byte_out) {
    int i;

    for (i = 0; i < num_byte; i++) {
        byte_out[i] = byte_in[i] ^ scramble_table_byte[i];
    }
}

inline int BTLERxProcessor::verify_payload_byte(int num_payload_byte, ADV_PDU_TYPE pdu_type) {
    // Should at least have 6 bytes for the MAC Address.
    // Also ensuring that there is at least 1 byte of data.
    if (num_payload_byte <= 6) {
        // printf("Error: Payload Too Short (only %d bytes)!\n", num_payload_byte);
        return -1;
    }

    if (pdu_type == ADV_IND || pdu_type == ADV_NONCONN_IND || pdu_type == SCAN_RSP || pdu_type == ADV_SCAN_IND) {
        return 0;
    } else if (pdu_type == ADV_DIRECT_IND || pdu_type == SCAN_REQ) {
        if (num_payload_byte != 12) {
            // printf("Error: Payload length %d bytes. Need to be 12 for PDU Type %s!\n", num_payload_byte, ADV_PDU_TYPE_STR[pdu_type]);
            return -1;
        }
    } else if (pdu_type == CONNECT_REQ) {
        if (num_payload_byte != 34) {
            // printf("Error: Payload length %d bytes. Need to be 34 for PDU Type %s!\n", num_payload_byte, ADV_PDU_TYPE_STR[pdu_type]);
            return -1;
        }
    } else {
        return -1;
    }

    return 0;
}

inline void BTLERxProcessor::resetOffsetTracking() {
}

inline void BTLERxProcessor::resetBitPacketIndex() {
    memset(rb_buf, 0, sizeof(rb_buf));
    packet_index = 0;
    bit_index = 0;
}

inline void BTLERxProcessor::resetToDefaultState() {
    parseState = Parse_State_Begin;
    access_address_ = 0;
    resetBitPacketIndex();
    crc_init_internal = crc_init_reorder(crc_initalVale);
}

inline void BTLERxProcessor::demodulateFSKBits(int num_demod_byte) {
    for (; packet_index < num_demod_byte; packet_index++) {
        for (; bit_index < 8; bit_index++) {
            if (samples_eaten >= static_cast<int>(dst_buffer.count)) {
                return;
            }

            const complex16_t& prev = (samples_eaten == 0) ? prev_sample_ : dst_buffer.p[samples_eaten - 1];
            const bool bitDecision = demod_bit(prev, dst_buffer.p[samples_eaten]);
            rb_buf[packet_index] = static_cast<uint8_t>(rb_buf[packet_index] | (bitDecision << bit_index));

            samples_eaten += SAMPLE_PER_SYMBOL;
        }

        bit_index = 0;
    }
}

inline void BTLERxProcessor::handleBeginState() {
    constexpr uint32_t validAccessAddress = DEFAULT_ACCESS_ADDR;

    int hit_idx = -1;

    for (int i = samples_eaten; i < static_cast<int>(dst_buffer.count); i += SAMPLE_PER_SYMBOL) {
        const complex16_t& prev = (i == 0) ? prev_sample_ : dst_buffer.p[i - 1];
        const bool bitDecision = demod_bit(prev, dst_buffer.p[i]);

        access_address_ = (access_address_ >> 1) | (static_cast<uint32_t>(bitDecision) << 31);

        if (access_address_ == validAccessAddress) {
            hit_idx = i + SAMPLE_PER_SYMBOL;
            break;
        }
    }

    if (hit_idx == -1) {
        // Process more samples.
        samples_eaten = static_cast<int>(dst_buffer.count);
        return;
    }

    samples_eaten = hit_idx;
    access_address_ = 0;
    resetBitPacketIndex();
    parseState = Parse_State_PDU_Header;
}

inline void BTLERxProcessor::handlePDUHeaderState() {
    if (samples_eaten >= static_cast<int>(dst_buffer.count)) {
        return;
    }

    demodulateFSKBits(NUM_PDU_HEADER_BYTE);

    if (packet_index < NUM_PDU_HEADER_BYTE || bit_index != 0) {
        // Packet spans a 512-sample buffer boundary: preserve state for next buffer.
        return;
    }

    scramble_byte(rb_buf, 2, scramble_table[channel_number], rb_buf);

    pdu_type = (ADV_PDU_TYPE)(rb_buf[0] & 0x0F);
    // uint8_t tx_add = ((rb_buf[0] & 0x40) != 0);
    // uint8_t rx_add = ((rb_buf[0] & 0x80) != 0);
    payload_len = (rb_buf[1] & 0x3F);

    // Not a valid Advertise Payload.
    if ((payload_len < 6) || (payload_len > 37)) {
        resetToDefaultState();
        return;
    } else {
        parseState = Parse_State_PDU_Payload;
    }
}

inline void BTLERxProcessor::handlePDUPayloadState() {
    const int num_demod_byte = (payload_len + 3);

    if (samples_eaten >= static_cast<int>(dst_buffer.count)) {
        return;
    }

    demodulateFSKBits(num_demod_byte + NUM_PDU_HEADER_BYTE);

    if (packet_index < (num_demod_byte + NUM_PDU_HEADER_BYTE) || bit_index != 0) {
        // Packet spans a 512-sample buffer boundary: preserve state for next buffer.
        return;
    }

    scramble_byte(rb_buf + 2, num_demod_byte, scramble_table[channel_number] + 2, rb_buf + 2);

    // Check CRC
    bool crc_flag = crc_check(rb_buf, payload_len + 2, crc_init_internal);
    // pkt_count++;

    // This should be the flag that determines if the data should be sent to the application layer.
    bool sendPacket = false;

    // Checking CRC and excluding Reserved PDU types.
    if (pdu_type < RESERVED0 && !crc_flag) {
        if (verify_payload_byte(payload_len, (ADV_PDU_TYPE)pdu_type) == 0) {
            sendPacket = true;
        }

        // TODO: Make this a packet builder function?
        if (sendPacket) {
            blePacketData.max_dB = max_dB;

            blePacketData.type = pdu_type;
            blePacketData.size = payload_len;

            blePacketData.macAddress[0] = rb_buf[7];
            blePacketData.macAddress[1] = rb_buf[6];
            blePacketData.macAddress[2] = rb_buf[5];
            blePacketData.macAddress[3] = rb_buf[4];
            blePacketData.macAddress[4] = rb_buf[3];
            blePacketData.macAddress[5] = rb_buf[2];

            // Skip Header Byte and MAC Address
            uint8_t startIndex = 8;

            int i;

            for (i = 0; i < payload_len - 6; i++) {
                blePacketData.data[i] = rb_buf[startIndex++];
            }

            blePacketData.dataLen = i;

            BLEPacketMessage data_message{&blePacketData};

            shared_memory.application_queue.push(data_message);
        }
    }

    resetToDefaultState();
}

void BTLERxProcessor::execute(const buffer_c8_t& buffer) {
    if (!configured) return;

    uint32_t max_squared = 0;
    int8_t peak_real = 0;
    int8_t peak_imag = 0;
    for (size_t i = 0; i < buffer.count; ++i) {
        const int32_t re = buffer.p[i].real();
        const int32_t im = buffer.p[i].imag();
        const uint32_t mag_sq = static_cast<uint32_t>(re * re + im * im);
        if (mag_sq > max_squared) {
            max_squared = mag_sq;
            peak_real = static_cast<int8_t>(re);
            peak_imag = static_cast<int8_t>(im);
        }
    }

    max_dB = static_cast<int32_t>(mag2_to_dbm_8bit_normalized(peak_real, peak_imag, 1.0f, 50.0f));

    // 4Mhz 2048 samples
    // Decimated by 4 to achieve 2048/4 = 512 samples at 1 sample per symbol.
    decim_0.execute(buffer, dst_buffer);
    feed_channel_stats(dst_buffer);

    samples_eaten = 0;

    while (samples_eaten < static_cast<int>(dst_buffer.count)) {
        // Handle parsing based on parseState
        if (parseState == Parse_State_Begin) {
            handleBeginState();
        }

        if (parseState == Parse_State_PDU_Header) {
            handlePDUHeaderState();
        }

        if (parseState == Parse_State_PDU_Payload) {
            handlePDUPayloadState();
        }
    }

    if (dst_buffer.count > 0) {
        prev_sample_ = dst_buffer.p[dst_buffer.count - 1];
    }
}

void BTLERxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::BTLERxConfigure)
        configure(*reinterpret_cast<const BTLERxConfigureMessage*>(message));
    else if (message->id == Message::ID::AudioBeep)
        on_beep_message(*reinterpret_cast<const AudioBeepMessage*>(message));
}

void BTLERxProcessor::on_beep_message(const AudioBeepMessage& message) {
    audio::dma::beep_start(message.freq, message.sample_rate, message.duration_ms);
}

void BTLERxProcessor::configure(const BTLERxConfigureMessage& message) {
    channel_number = (message.channel_number < 40) ? message.channel_number : 37;
    decim_0.configure(taps_BTLE_Dual_PHY.taps);
    prev_sample_ = {0, 0};
    resetToDefaultState();

    configured = true;
}

int main() {
    audio::dma::init_audio_out();
    EventDispatcher event_dispatcher{std::make_unique<BTLERxProcessor>()};
    event_dispatcher.run();
    return 0;
}
