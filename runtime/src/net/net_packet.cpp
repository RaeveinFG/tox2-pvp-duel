#include "net/net_packet.h"

#include <algorithm>

#include "net/byte_packing.h"

namespace tox2::net {
namespace {

void writeData(ByteWriter& out, const DataBody& data) {
    out.number(data.messages_received);
    out.number(data.message_number);
    out.number(data.message_kind);
    const std::size_t message_size = std::min(data.message.size(), kMaxMessageBytes);
    out.number(static_cast<std::uint16_t>(message_size));
    out.raw(std::span(data.message).first(message_size));
    out.number(data.run);
    out.number(data.pads_received);
    out.number(data.first_tick);
    const std::size_t pad_count = std::min(data.pads.size(), kMaxPadsInPacket);
    out.number(static_cast<std::uint8_t>(pad_count));
    for (std::size_t i = 0; i < pad_count; ++i) {
        const NetPad& pad = data.pads[i];
        out.number(pad.buttons);
        out.number(pad.left_x);
        out.number(pad.left_y);
        out.number(pad.right_x);
        out.number(pad.right_y);
        out.number(pad.command);
    }
    const std::size_t hash_count = std::min(data.hashes.size(), kMaxHashesInPacket);
    out.number(static_cast<std::uint8_t>(hash_count));
    for (std::size_t i = 0; i < hash_count; ++i) {
        out.number(data.hashes[i].tick);
        out.number(data.hashes[i].hash);
    }
}

bool readData(ByteReader& in, DataBody& data) {
    data.messages_received = in.number<std::uint32_t>();
    data.message_number = in.number<std::uint32_t>();
    data.message_kind = in.number<std::uint8_t>();
    const std::size_t message_size = in.number<std::uint16_t>();
    if (message_size > kMaxMessageBytes) return false;
    data.message = in.raw(message_size);
    data.run = in.number<std::uint16_t>();
    data.pads_received = in.number<std::uint32_t>();
    data.first_tick = in.number<std::uint32_t>();
    const std::size_t pad_count = in.number<std::uint8_t>();
    if (pad_count > kMaxPadsInPacket) return false;
    for (std::size_t i = 0; i < pad_count && !in.failed(); ++i) {
        NetPad pad;
        pad.buttons = in.number<std::uint16_t>();
        pad.left_x = in.number<std::uint8_t>();
        pad.left_y = in.number<std::uint8_t>();
        pad.right_x = in.number<std::uint8_t>();
        pad.right_y = in.number<std::uint8_t>();
        pad.command = in.number<std::uint16_t>();
        data.pads.push_back(pad);
    }
    const std::size_t hash_count = in.number<std::uint8_t>();
    if (hash_count > kMaxHashesInPacket) return false;
    for (std::size_t i = 0; i < hash_count && !in.failed(); ++i) {
        HashEntry entry;
        entry.tick = in.number<std::uint32_t>();
        entry.hash = in.number<std::uint64_t>();
        data.hashes.push_back(entry);
    }
    return true;
}

}  // namespace

std::vector<std::uint8_t> encodePacket(const Packet& packet) {
    ByteWriter out;
    out.number(kPacketMagic);
    out.number(kPacketVersion);
    out.number(static_cast<std::uint8_t>(packet.header.type));
    out.number(packet.header.token);
    out.number(packet.header.sent);
    out.number(packet.header.echo);
    out.number(packet.header.echo_age);
    switch (packet.header.type) {
        case PacketType::Hello:
            out.number(packet.hello.nonce);
            out.number(packet.hello.build);
            out.number(packet.hello.game);
            break;
        case PacketType::Welcome: out.number(packet.welcome.nonce); break;
        case PacketType::Refuse:
        case PacketType::Bye:
            out.number(packet.end.nonce);
            out.number(static_cast<std::uint8_t>(packet.end.reason));
            break;
        case PacketType::Data: writeData(out, packet.data); break;
    }
    return out.take();
}

std::optional<std::uint8_t> packetVersion(std::span<const std::uint8_t> bytes) {
    ByteReader in(bytes);
    const auto magic = in.number<std::uint32_t>();
    const auto version = in.number<std::uint8_t>();
    if (in.failed() || magic != kPacketMagic) return std::nullopt;
    return version;
}

std::optional<Packet> decodePacket(std::span<const std::uint8_t> bytes) {
    if (bytes.size() > kMaxPacketBytes || packetVersion(bytes) != kPacketVersion) return std::nullopt;
    ByteReader in(bytes.subspan(sizeof(std::uint32_t) + sizeof(std::uint8_t)));
    Packet packet;
    const auto type = in.number<std::uint8_t>();
    packet.header.token = in.number<std::uint64_t>();
    packet.header.sent = in.number<std::uint32_t>();
    packet.header.echo = in.number<std::uint32_t>();
    packet.header.echo_age = in.number<std::uint32_t>();
    switch (type) {
        case static_cast<std::uint8_t>(PacketType::Hello):
            packet.header.type = PacketType::Hello;
            packet.hello.nonce = in.number<std::uint64_t>();
            packet.hello.build = in.number<std::uint64_t>();
            packet.hello.game = in.number<std::uint64_t>();
            break;
        case static_cast<std::uint8_t>(PacketType::Welcome):
            packet.header.type = PacketType::Welcome;
            packet.welcome.nonce = in.number<std::uint64_t>();
            break;
        case static_cast<std::uint8_t>(PacketType::Refuse):
        case static_cast<std::uint8_t>(PacketType::Bye): {
            packet.header.type = static_cast<PacketType>(type);
            packet.end.nonce = in.number<std::uint64_t>();
            const auto reason = in.number<std::uint8_t>();
            if (reason > static_cast<std::uint8_t>(EndReason::Desync)) return std::nullopt;
            packet.end.reason = static_cast<EndReason>(reason);
            break;
        }
        case static_cast<std::uint8_t>(PacketType::Data):
            packet.header.type = PacketType::Data;
            if (!readData(in, packet.data)) return std::nullopt;
            break;
        default: return std::nullopt;
    }
    if (!in.complete()) return std::nullopt;
    return packet;
}

}  // namespace tox2::net
