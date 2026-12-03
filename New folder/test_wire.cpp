#include "wire.hpp"
#include <iostream>
#include <array>
#include <cstring>

// Test the frozen protocol parsing
int main() {
    // Create a valid test packet with transmitter format
    std::array<uint8_t, 1960> test_packet = {};
    
    // Magic: "AUDP"
    test_packet[0] = 0x41;
    test_packet[1] = 0x55;
    test_packet[2] = 0x44;
    test_packet[3] = 0x50;
    
    // Version: 1
    test_packet[4] = 0x01;
    
    // Header size: 40
    test_packet[5] = 0x28;
    
    // Flags and reserved (6-7): 0x0000
    test_packet[6] = 0x00;
    test_packet[7] = 0x00;
    
    // Session ID (8-15): 0x0000000000000001 (big-endian)
    test_packet[15] = 0x01;
    
    // Sequence (16-19): 0x00000000 (big-endian)
    test_packet[16] = 0x00;
    test_packet[17] = 0x00;
    test_packet[18] = 0x00;
    test_packet[19] = 0x00;
    
    // Sample position (20-27): 0x0000000000000000 (big-endian)
    test_packet[20] = 0x00;
    test_packet[21] = 0x00;
    test_packet[22] = 0x00;
    test_packet[23] = 0x00;
    test_packet[24] = 0x00;
    test_packet[25] = 0x00;
    test_packet[26] = 0x00;
    test_packet[27] = 0x00;
    
    // Timestamp (28-35): 0x0000000000000000 (big-endian)
    test_packet[28] = 0x00;
    test_packet[29] = 0x00;
    test_packet[30] = 0x00;
    test_packet[31] = 0x00;
    test_packet[32] = 0x00;
    test_packet[33] = 0x00;
    test_packet[34] = 0x00;
    test_packet[35] = 0x00;
    
    // Payload size (36-37): 1920 (big-endian = 0x0780)
    test_packet[36] = 0x07;
    test_packet[37] = 0x80;
    
    // Reserved (38-39): 0x0000
    test_packet[38] = 0x00;
    test_packet[39] = 0x00;
    
    // Fill rest with dummy PCM data
    for (size_t i = 40; i < test_packet.size(); ++i)
        test_packet[i] = 0xAB;
    
    rojan::WireLayout layout;
    auto result = layout.decode(std::span<const uint8_t>(test_packet));
    
    if (!result) {
        std::cerr << "FAIL: Failed to decode valid packet\n";
        return 1;
    }
    
    const auto& header = *result;
    std::cout << "PASS: Packet decoded successfully\n";
    std::cout << "  Session: " << header.session << "\n";
    std::cout << "  Sequence: " << header.sequence << "\n";
    std::cout << "  Position: " << header.position << "\n";
    std::cout << "  Timestamp: " << header.timestamp_ns << "\n";
    std::cout << "  Frames: " << header.frames << "\n";
    std::cout << "  Payload bytes: " << header.payload_bytes << "\n";
    
    // Verify frame count is derived from payload (1920 / 4 = 480)
    if (header.frames != 240) {
        std::cerr << "FAIL: Frame count incorrect. Expected 240, got " << header.frames << "\n";
        return 1;
    }
    
    std::cout << "PASS: Frame count correctly derived from payload size\n";
    return 0;
}
