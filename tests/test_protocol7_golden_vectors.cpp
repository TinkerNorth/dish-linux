// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Canonical 11 Protocol v7 golden hex vectors (0x0019..0x0020 desktop/touch/
// pen/clipboard/session-mode + 0x07 Cursor Pos/Std/Shape) plus Moonlight
// NV_TOUCH_PACKET / NV_PEN_PACKET 40-byte wire layout verification.

#include <catch2/catch_test_macros.hpp>

#include "Network/SatelliteClient.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightWire.h"
#include "core/screen/ScreenWire.h"
#include "core/wire/SessionCrypto.h"

#include <QHostAddress>
#include <QUdpSocket>

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

std::uint32_t readU32Be(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24U) | (static_cast<std::uint32_t>(p[1]) << 16U) |
           (static_cast<std::uint32_t>(p[2]) << 8U) | static_cast<std::uint32_t>(p[3]);
}

std::vector<std::uint8_t>
receiveDecryptedPlaintext(QUdpSocket& server,
                          const std::array<std::uint8_t, dish::wire::kCryptoKeySize>& key) {
    REQUIRE(server.waitForReadyRead(1000));
    std::vector<std::uint8_t> datagram(static_cast<std::size_t>(server.pendingDatagramSize()));
    const qint64 n = server.readDatagram(reinterpret_cast<char*>(datagram.data()),
                                         static_cast<qint64>(datagram.size()));
    REQUIRE(n == static_cast<qint64>(datagram.size()));
    // SatelliteClient UDP outer header: token(4 BE) + counter(4 BE) + AEAD ciphertext(pt + 16 tag)
    REQUIRE(datagram.size() >= 8U + 16U);
    const std::uint32_t token = readU32Be(datagram.data());
    const std::uint32_t counter = readU32Be(datagram.data() + 4);
    const std::size_t ctLen = datagram.size() - 8U;
    std::vector<std::uint8_t> plain(ctLen - 16U);
    unsigned long long ptLen = 0ULL;
    const bool ok =
        dish::wire::decryptPacket(key.data(), dish::wire::kDirClientToServer, counter, token,
                                  datagram.data() + 8, ctLen, plain.data(), &ptLen);
    REQUIRE(ok);
    plain.resize(static_cast<std::size_t>(ptLen));
    return plain;
}

template <std::size_t N>
void checkBytes(const std::vector<std::uint8_t>& actual,
                const std::array<std::uint8_t, N>& expected) {
    REQUIRE(actual.size() == N);
    for (std::size_t i = 0; i < N; ++i) { CHECK(actual[i] == expected[i]); }
}

} // namespace

TEST_CASE("Protocol v7 golden hex vectors 1..8 (SatelliteClient UDP framed plaintext)",
          "[protocol][v7][golden]") {
    namespace proto = dish::proto;
    using dish::net::SatelliteClient;

    QUdpSocket server;
    REQUIRE(server.bind(QHostAddress::LocalHost, 0));

    const std::array<std::uint8_t, 4> token{0x11U, 0x22U, 0x33U, 0x44U};
    std::array<std::uint8_t, dish::wire::kCryptoKeySize> key{};
    key.fill(0x5AU);

    SatelliteClient client;
    client.setConnectionParams(token, key, proto::kProtocolVersion);
    REQUIRE(client.openSocket(std::string("127.0.0.1"), static_cast<int>(server.localPort())));

    // 1. 0x0019 MSG_KEYBOARD (14 B)
    REQUIRE(client.sendKeyboard(0x0006U, 0x01U, 0x01U, 0x002AU, 0x01020304U));
    checkBytes(receiveDecryptedPlaintext(server, key),
               std::array<std::uint8_t, 14>{0x00U, 0x19U, 0x00U, 0x0AU, 0x06U, 0x00U, 0x01U, 0x01U,
                                            0x2AU, 0x00U, 0x04U, 0x03U, 0x02U, 0x01U});

    // 2. 0x001A MSG_TEXT (10 B)
    REQUIRE(client.sendText(7U, "Hi", 2U));
    checkBytes(receiveDecryptedPlaintext(server, key),
               std::array<std::uint8_t, 10>{0x00U, 0x1AU, 0x00U, 0x06U, 0x07U, 0x00U, 0x02U, 0x00U,
                                            0x48U, 0x69U});

    // 3. 0x001B MSG_POINTER_ABS (20 B)
    REQUIRE(client.sendPointerAbs(0x8000U, 0x4000U, 0x01U, 0x07U, -120, 60, 5U, 100000U));
    checkBytes(receiveDecryptedPlaintext(server, key),
               std::array<std::uint8_t, 20>{0x00U, 0x1BU, 0x00U, 0x10U, 0x00U, 0x80U, 0x00U,
                                            0x40U, 0x01U, 0x07U, 0x88U, 0xFFU, 0x3CU, 0x00U,
                                            0x05U, 0x00U, 0xA0U, 0x86U, 0x01U, 0x00U});

    // 4. 0x001C MSG_POINTER_REL (18 B)
    REQUIRE(client.sendPointerRel(-15, 24, 0x02U, 0x03U, 120, -60, 1000000U));
    checkBytes(receiveDecryptedPlaintext(server, key),
               std::array<std::uint8_t, 18>{0x00U, 0x1CU, 0x00U, 0x0EU, 0xF1U, 0xFFU, 0x18U, 0x00U,
                                            0x02U, 0x03U, 0x78U, 0x00U, 0xC4U, 0xFFU, 0x40U, 0x42U,
                                            0x0FU, 0x00U});

    // 5. 0x001D MSG_TOUCH (22 B)
    SatelliteClient::TouchContactV7 contact{};
    contact.pointerId = 1U;
    contact.eventType = 1U;
    contact.rotationDeg = 0xFFU;
    contact.normX = 0x4000U;
    contact.normY = 0x8000U;
    contact.pressure = 0xFFFFU;
    contact.contactRadius = 20U;
    REQUIRE(client.sendTouchV7(&contact, 1U, 0U));
    checkBytes(receiveDecryptedPlaintext(server, key),
               std::array<std::uint8_t, 22>{0x00U, 0x1DU, 0x00U, 0x12U, 0x01U, 0x00U, 0x00U, 0x00U,
                                            0x01U, 0x00U, 0x00U, 0x00U, 0x01U, 0xFFU, 0x00U, 0x40U,
                                            0x00U, 0x80U, 0xFFU, 0xFFU, 0x14U, 0x00U});

    // 6. 0x001E MSG_PEN (22 B)
    REQUIRE(client.sendPenV7(2U, 0x11U, 0x2000U, 0x6000U, 0x8000U, -30, 45, 180U, 1000U));
    checkBytes(receiveDecryptedPlaintext(server, key),
               std::array<std::uint8_t, 22>{0x00U, 0x1EU, 0x00U, 0x12U, 0x02U, 0x11U, 0x00U, 0x20U,
                                            0x00U, 0x60U, 0x00U, 0x80U, 0xE2U, 0xFFU, 0x2DU, 0x00U,
                                            0xB4U, 0x00U, 0xE8U, 0x03U, 0x00U, 0x00U});

    // 7. 0x001F MSG_CLIPBOARD (16 B)
    const std::array<std::uint8_t, 2> okBytes{'O', 'K'};
    REQUIRE(client.sendClipboardChunk(0x11223344U, 0U, 1U, 0U, okBytes.data(), okBytes.size()));
    checkBytes(receiveDecryptedPlaintext(server, key),
               std::array<std::uint8_t, 16>{0x00U, 0x1FU, 0x00U, 0x0CU, 0x11U, 0x22U, 0x33U, 0x44U,
                                            0x00U, 0x00U, 0x00U, 0x01U, 0x00U, 0x00U, 0x4FU,
                                            0x4BU});

    // 8. 0x0020 MSG_SESSION_MODE (12 B)
    REQUIRE(client.sendSessionMode(1U, 2U, 3U, 42U));
    checkBytes(receiveDecryptedPlaintext(server, key),
               std::array<std::uint8_t, 12>{0x00U, 0x20U, 0x00U, 0x08U, 0x01U, 0x02U, 0x00U, 0x03U,
                                            0x00U, 0x00U, 0x00U, 0x2AU});

    client.closeSocket();
}

TEST_CASE("Protocol v7 golden hex vectors 9..11 (MediaKind::Cursor 0x07)",
          "[protocol][v7][golden][cursor]") {
    using namespace dish::screen;
    std::array<std::uint8_t, 64> buf{};

    // 9. Cursor Pos (12 B)
    CursorMessage pos{};
    pos.visible = true;
    pos.shapeGen = 3U;
    pos.x = 960;
    pos.y = 540;
    const std::size_t posLen = encodeCursor(pos, buf);
    REQUIRE(posLen == 12U);
    const std::array<std::uint8_t, 12> kPosExpected{0x07U, 0x01U, 0x00U, 0x03U, 0x03U, 0xC0U,
                                                    0x02U, 0x1CU, 0x00U, 0x00U, 0x00U, 0x00U};
    for (std::size_t i = 0; i < posLen; ++i) { CHECK(buf[i] == kPosExpected[i]); }
    const auto decPos = decodeCursor(std::span<const std::uint8_t>(buf.data(), posLen));
    REQUIRE(decPos.has_value());
    CHECK(decPos->visible);
    CHECK(decPos->x == 960);
    CHECK(decPos->y == 540);

    // 10. Cursor Std (13 B)
    CursorMessage stdMsg{};
    stdMsg.visible = true;
    stdMsg.standardShape = true;
    stdMsg.shapeGen = 4U;
    stdMsg.x = -10;
    stdMsg.y = 20;
    stdMsg.hotspotX = 4U;
    stdMsg.hotspotY = 8U;
    stdMsg.standardShapeId = 2U;
    const std::size_t stdLen = encodeCursor(stdMsg, buf);
    REQUIRE(stdLen == 13U);
    const std::array<std::uint8_t, 13> kStdExpected{0x07U, 0x05U, 0x00U, 0x04U, 0xFFU, 0xF6U, 0x00U,
                                                    0x14U, 0x00U, 0x04U, 0x00U, 0x08U, 0x02U};
    for (std::size_t i = 0; i < stdLen; ++i) { CHECK(buf[i] == kStdExpected[i]); }
    const auto decStd = decodeCursor(std::span<const std::uint8_t>(buf.data(), stdLen));
    REQUIRE(decStd.has_value());
    CHECK(decStd->standardShape);
    CHECK(decStd->standardShapeId == 2U);
    CHECK(decStd->x == -10);

    // 11. Cursor Shape (22 B)
    const std::array<std::uint8_t, 4> pixel{0x4FU, 0xE3U, 0xFFU, 0xFFU};
    CursorMessage shp{};
    shp.visible = true;
    shp.hasShape = true;
    shp.shapeGen = 5U;
    shp.x = 100;
    shp.y = 200;
    shp.width = 1U;
    shp.height = 1U;
    shp.chunkIdx = 0U;
    shp.chunkTotal = 1U;
    shp.shapeData = pixel;
    const std::size_t shpLen = encodeCursor(shp, buf);
    REQUIRE(shpLen == 22U);
    const std::array<std::uint8_t, 22> kShpExpected{
        0x07U, 0x03U, 0x00U, 0x05U, 0x00U, 0x64U, 0x00U, 0xC8U, 0x00U, 0x00U, 0x00U,
        0x00U, 0x00U, 0x01U, 0x00U, 0x01U, 0x00U, 0x01U, 0x4FU, 0xE3U, 0xFFU, 0xFFU};
    for (std::size_t i = 0; i < shpLen; ++i) { CHECK(buf[i] == kShpExpected[i]); }
    const auto decShp = decodeCursor(std::span<const std::uint8_t>(buf.data(), shpLen));
    REQUIRE(decShp.has_value());
    REQUIRE(decShp->shapeData.size() == 4U);
    CHECK(decShp->shapeData[0] == 0x4FU);
}

TEST_CASE("Moonlight Multi-Touch and Pen encode exact 40-byte wire structs (36 B NV payload)",
          "[moonlight][wire][touch][pen]") {
    using namespace dish::moonwire;

    CHECK(kMultiTouchSize == 40U);
    CHECK(kPenSize == 40U);

    std::array<std::uint8_t, kMultiTouchSize> touchBuf{};
    const std::size_t touchLen = encodeMultiTouch(touchBuf.data(), 0x01U, 0x01020304U, 0.25F, 0.75F,
                                                  0.5F, 0.02F, 0.01F, 180U);
    REQUIRE(touchLen == 40U);
    // Outer header: u16 LE type (0x0206) + u16 LE payloadLen (36 = 0x24)
    CHECK(touchBuf[0] == 0x06U);
    CHECK(touchBuf[1] == 0x02U);
    CHECK(touchBuf[2] == 36U);
    CHECK(touchBuf[3] == 0U);
    // Inner NV_INPUT_HEADER: u32 BE body size (32 = 0x00000020) + u32 LE magic (0x55000001)
    CHECK(touchBuf[4] == 0x00U);
    CHECK(touchBuf[5] == 0x00U);
    CHECK(touchBuf[6] == 0x00U);
    CHECK(touchBuf[7] == 32U);
    CHECK(touchBuf[8] == 0x01U);
    CHECK(touchBuf[11] == 0x55U);
    // Body fields: eventType(12), zero(13), rotation u16 LE(14..15), pointerId u32 LE(16..19)
    CHECK(touchBuf[12] == 0x01U);
    CHECK(touchBuf[13] == 0x00U);
    CHECK(touchBuf[14] == 180U);
    CHECK(touchBuf[15] == 0U);
    CHECK(touchBuf[16] == 0x04U);
    CHECK(touchBuf[19] == 0x01U);
    float x = 0.0F;
    float y = 0.0F;
    float p = 0.0F;
    float maj = 0.0F;
    float minVal = 0.0F;
    std::memcpy(&x, touchBuf.data() + 20, 4U);
    std::memcpy(&y, touchBuf.data() + 24, 4U);
    std::memcpy(&p, touchBuf.data() + 28, 4U);
    std::memcpy(&maj, touchBuf.data() + 32, 4U);
    std::memcpy(&minVal, touchBuf.data() + 36, 4U);
    CHECK(x == 0.25F);
    CHECK(y == 0.75F);
    CHECK(p == 0.5F);
    CHECK(maj == 0.02F);
    CHECK(minVal == 0.01F);

    std::array<std::uint8_t, kPenSize> penBuf{};
    const std::size_t penLen =
        encodePen(penBuf.data(), 0x02U, 0x01U, 0x03U, 0.5F, 0.25F, 0.875F, 0.0F, 0.0F, 270U, 45U);
    REQUIRE(penLen == 40U);
    CHECK(penBuf[2] == 36U);
    CHECK(penBuf[7] == 32U);
    CHECK(penBuf[8] == 0x02U);
    CHECK(penBuf[11] == 0x55U);
    CHECK(penBuf[12] == 0x02U); // eventType
    CHECK(penBuf[13] == 0x01U); // toolType
    CHECK(penBuf[14] == 0x03U); // penButtons
    CHECK(penBuf[15] == 0x00U); // zero
    // float32 x(16..19), y(20..23), pressure(24..27), major(28..31), minor(32..35),
    // rotation u16(36..37), tilt u8(38), zero(39).
    float penX = 0.0F;
    float penP = 0.0F;
    std::memcpy(&penX, penBuf.data() + 16, 4U);
    std::memcpy(&penP, penBuf.data() + 24, 4U);
    CHECK(penX == 0.5F);
    CHECK(penP == 0.875F);
    const auto rot =
        static_cast<std::uint16_t>(penBuf[36] | (static_cast<std::uint16_t>(penBuf[37]) << 8U));
    CHECK(rot == 270U);
    CHECK(penBuf[38] == 45U);
    CHECK(penBuf[39] == 0U);
}
