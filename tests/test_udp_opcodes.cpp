// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/SatelliteClient.h"
#include "core/model/Protocol.h"
#include "core/reducer/CloseNotify.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>

using dish::net::SatelliteClient;
namespace proto = dish::proto;
namespace reducer = dish::reducer;

TEST_CASE("kept opcode constants match the protocol-1 values", "[udp][opcodes]") {
    REQUIRE(SatelliteClient::kMsgInput == 0x0001);
    REQUIRE(SatelliteClient::kMsgHeartbeatPing == 0x0002);
    REQUIRE(SatelliteClient::kMsgHeartbeatAck == 0x0003);
    REQUIRE(SatelliteClient::kMsgRumble == 0x0009);
    REQUIRE(SatelliteClient::kMsgMotion == 0x000A);
    REQUIRE(SatelliteClient::kMsgBattery == 0x000B);
    REQUIRE(SatelliteClient::kMsgTouchpad == 0x000C);
    REQUIRE(SatelliteClient::kMsgLightbar == 0x000D);
    REQUIRE(SatelliteClient::kMsgSessionClose == 0x000F);
}

TEST_CASE("the protocol-2 opcodes extend the range contiguously", "[udp][opcodes]") {
    REQUIRE(SatelliteClient::kMsgTriggerEffects == 0x0010);
    REQUIRE(SatelliteClient::kMsgPlayerLeds == 0x0011);
    REQUIRE(SatelliteClient::kMsgMicAudio == 0x0012);
    REQUIRE(SatelliteClient::kMsgSpeakerAudio == 0x0013);
    REQUIRE(SatelliteClient::kMsgMicLed == 0x0014);
    REQUIRE(SatelliteClient::kMsgHapticAudio == 0x0015); // protocol 3
    REQUIRE(SatelliteClient::kMsgPointer == 0x0016);     // protocol 5
    REQUIRE(SatelliteClient::kMsgPointerRefused == 0x0017);
    // The MIC_LED state vocabulary is satellite MIC_LED_STATE_*, verbatim.
    REQUIRE(proto::kMicLedStateOff == 0);
    REQUIRE(proto::kMicLedStateOn == 1);
    REQUIRE(proto::kMicLedStatePulse == 2);
    REQUIRE(proto::kMicLedStateCount == 3);
    REQUIRE(proto::kPointerRefusedCleared == 0);
    REQUIRE(proto::kPointerRefusedBlocked == 1);
    REQUIRE(proto::kHostDenyDisabledByHost == "disabledByHost");
    REQUIRE(proto::kHostDenyNotSupported == "notSupported");
}

// 0x0004..0x0008 and 0x000E were the topology opcodes, now removed. A test
// cannot name a member that no longer compiles, so re-introducing one instead
// forces an edit to this list, which surfaces the regression in review.
TEST_CASE("deleted topology opcodes are absent from the opcode set", "[udp][opcodes]") {
    constexpr std::array<std::uint16_t, 9> kept = {
        SatelliteClient::kMsgInput,        SatelliteClient::kMsgHeartbeatPing,
        SatelliteClient::kMsgHeartbeatAck, SatelliteClient::kMsgRumble,
        SatelliteClient::kMsgMotion,       SatelliteClient::kMsgBattery,
        SatelliteClient::kMsgTouchpad,     SatelliteClient::kMsgLightbar,
        SatelliteClient::kMsgSessionClose};
    for (auto op : kept) {
        const bool isDeletedTopologyOpcode = op == 0x0004 || op == 0x0005 || op == 0x0006 ||
                                             op == 0x0007 || op == 0x0008 || op == 0x000E;
        REQUIRE_FALSE(isDeletedTopologyOpcode);
    }
}

TEST_CASE("parseHeartbeatAck decodes backend/count/epoch/bitmap", "[udp][heartbeat]") {
    // backendAvailable(1) + totalActiveControllers(1) + epoch(u16 BE) +
    // activeBitmap(u16 BE). epoch 0x0102 = 258; bitmap 0x0005 = controllers 0,2.
    const std::uint8_t payload[6] = {0x01, 0x03, 0x01, 0x02, 0x00, 0x05};
    const auto ack = SatelliteClient::parseHeartbeatAck(payload, sizeof(payload));
    REQUIRE(ack.has_value());
    REQUIRE(ack->backendAvailable);
    REQUIRE(ack->totalActiveControllers == 3);
    REQUIRE(ack->epoch == 0x0102);
    REQUIRE(ack->activeBitmap == 0x0005);
}

TEST_CASE("parseHeartbeatAck reads backendAvailable=false", "[udp][heartbeat]") {
    const std::uint8_t payload[6] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const auto ack = SatelliteClient::parseHeartbeatAck(payload, sizeof(payload));
    REQUIRE(ack.has_value());
    REQUIRE_FALSE(ack->backendAvailable);
    REQUIRE(ack->totalActiveControllers == 0);
    REQUIRE(ack->epoch == 0);
    REQUIRE(ack->activeBitmap == 0);
}

TEST_CASE("parseHeartbeatAck rejects a bare (pre-protocol-1) ack", "[udp][heartbeat]") {
    // nullopt still counts as liveness; only the reconcile fields go unset.
    const std::uint8_t shortPayload[3] = {0x01, 0x00, 0x00};
    REQUIRE_FALSE(SatelliteClient::parseHeartbeatAck(shortPayload, sizeof(shortPayload)));
    REQUIRE_FALSE(SatelliteClient::parseHeartbeatAck(nullptr, 0));
    REQUIRE(proto::kHeartbeatAckPayloadBytes == 6);
}

TEST_CASE("parseHeartbeatAck epoch/bitmap are big-endian", "[udp][heartbeat]") {
    const std::uint8_t payload[6] = {0x01, 0x01, 0xAB, 0xCD, 0x80, 0x01};
    const auto ack = SatelliteClient::parseHeartbeatAck(payload, sizeof(payload));
    REQUIRE(ack->epoch == 0xABCD);        // BE: high byte first
    REQUIRE(ack->activeBitmap == 0x8001); // controllers 0 and 15
}

TEST_CASE("close-notify reason maps to the right teardown action", "[udp][close]") {
    using reducer::CloseAction;
    REQUIRE(reducer::closeActionForReason(proto::kCloseReasonUnpaired) ==
            CloseAction::DropKeyRePair);
    REQUIRE(reducer::closeActionForReason(proto::kCloseReasonReplaced) == CloseAction::StayDown);
    REQUIRE(reducer::closeActionForReason(proto::kCloseReasonShutdown) ==
            CloseAction::RetryBackoff);
    REQUIRE(reducer::closeActionForReason(proto::kCloseReasonKicked) == CloseAction::RetryBackoff);
}

TEST_CASE("close-notify reason bytes match the contract", "[udp][close]") {
    REQUIRE(proto::kCloseReasonShutdown == 0);
    REQUIRE(proto::kCloseReasonKicked == 1);
    REQUIRE(proto::kCloseReasonReplaced == 2);
    REQUIRE(proto::kCloseReasonUnpaired == 3);
    REQUIRE(reducer::closeReasonName(proto::kCloseReasonUnpaired) == "unpaired");
    REQUIRE(reducer::closeReasonName(proto::kCloseReasonKicked) == "kicked");
}

TEST_CASE("parseRumbleMessage decodes the 7-byte BE payload", "[udp][rumble]") {
    // ctrlIdx(1) strong(2 BE) weak(2 BE) durMs(2 BE).
    const std::uint8_t payload[7] = {0x02, 0x12, 0x34, 0x56, 0x78, 0x01, 0xF4};
    const auto rm = SatelliteClient::parseRumbleMessage(payload, sizeof(payload));
    REQUIRE(rm.has_value());
    REQUIRE(rm->controllerIndex == 2);
    REQUIRE(rm->strongMagnitude == 0x1234);
    REQUIRE(rm->weakMagnitude == 0x5678);
    REQUIRE(rm->durationMs == 500);
}

TEST_CASE("parseLightbarMessage decodes ctrlIdx + rgb", "[udp][lightbar]") {
    const std::uint8_t payload[4] = {0x03, 0xFF, 0x80, 0x00};
    const auto lm = SatelliteClient::parseLightbarMessage(payload, sizeof(payload));
    REQUIRE(lm.has_value());
    REQUIRE(lm->controllerIndex == 3);
    REQUIRE(lm->r == 0xFF);
    REQUIRE(lm->g == 0x80);
    REQUIRE(lm->b == 0x00);
}

TEST_CASE("protocol-5 session pointer payload is exact 18-byte TouchpadReportV2 with no ctrlIdx",
          "[udp][pointer][v5]") {
    reducer::TouchpadForward f;
    f.finger0Active = true;
    f.finger0Id = 7;
    f.finger0X = 1234;
    f.finger0Y = -4321;
    f.finger1Active = true;
    f.finger1Id = 9;
    f.finger1X = -100;
    f.finger1Y = 200;
    f.buttonPressed = true;
    f.rightPressed = true;
    f.eventTimeMs = 0x11223344u;
    f.scrollV = -120;

    const auto sessionPayload = SatelliteClient::encodeSessionPointerPayload(f);
    const auto padPayload = SatelliteClient::encodePointerPayload(/*controllerIndex=*/3, f);
    REQUIRE(sessionPayload.size() == 18U);
    REQUIRE(padPayload.size() == 19U);
    REQUIRE(padPayload[0] == 3U);
    for (std::size_t i = 0; i < sessionPayload.size(); ++i) {
        REQUIRE(sessionPayload[i] == padPayload[i + 1]);
    }
}

TEST_CASE("parsePointerRefusedMessage decodes 1-byte UIPI edge and rejects unknown values",
          "[udp][pointer][v5]") {
    const std::uint8_t blocked[1] = {proto::kPointerRefusedBlocked};
    const auto m1 = SatelliteClient::parsePointerRefusedMessage(blocked, sizeof(blocked));
    REQUIRE(m1.has_value());
    REQUIRE(m1->refused);

    const std::uint8_t cleared[1] = {proto::kPointerRefusedCleared};
    const auto m0 = SatelliteClient::parsePointerRefusedMessage(cleared, sizeof(cleared));
    REQUIRE(m0.has_value());
    REQUIRE_FALSE(m0->refused);

    const std::uint8_t bogus[1] = {2};
    REQUIRE_FALSE(SatelliteClient::parsePointerRefusedMessage(bogus, sizeof(bogus)));
    REQUIRE_FALSE(SatelliteClient::parsePointerRefusedMessage(nullptr, 0));
}

TEST_CASE("computeOtherSlots isolates peer occupancy from HEARTBEAT_ACK without peer names",
          "[udp][heartbeat][v5]") {
    REQUIRE(proto::computeOtherSlots(3, 0x0001u) == 2); // 1 yours, 2 elsewhere
    REQUIRE(proto::computeOtherSlots(2, 0x0005u) == 0); // 2 yours, 0 elsewhere
    REQUIRE(proto::computeOtherSlots(1, 0x0007u) == 0); // clamped at 0
    REQUIRE(proto::computeOtherSlots(16, 0x0003u) == 14);
}

TEST_CASE("packHeartbeatAck and unpackHeartbeatAck round-trip every field without tearing",
          "[udp][heartbeat]") {
    // Bit 63 clear means absent (initial / reset).
    CHECK_FALSE(proto::unpackHeartbeatAck(0U).has_value());
    CHECK_FALSE(proto::unpackHeartbeatAck(0x7FFFFFFFFFFFFFFFULL).has_value());

    // Idle healthy host: backendAvailable=false, totalActiveControllers=0, epoch=4, bitmap=0.
    const std::uint64_t idle = proto::packHeartbeatAck(false, 0U, 4U, 0x0000U);
    CHECK((idle & proto::kPackedHeartbeatAckPresentBit) != 0U);
    CHECK(((idle >> 40U) & 1U) == 0U);
    const auto idleOut = proto::unpackHeartbeatAck(idle);
    REQUIRE(idleOut.has_value());
    CHECK_FALSE(idleOut->backendAvailable);
    CHECK(idleOut->totalActiveControllers == 0U);
    CHECK(idleOut->epoch == 4U);
    CHECK(idleOut->activeBitmap == 0x0000U);

    // Active host with extreme field values across all bit ranges.
    const std::uint64_t active = proto::packHeartbeatAck(true, 255U, 0xABCDU, 0x8001U);
    CHECK((active & proto::kPackedHeartbeatAckPresentBit) != 0U);
    CHECK(((active >> 40U) & 1U) == 1U);
    CHECK(((active >> 32U) & 0xFFU) == 255U);
    CHECK(((active >> 16U) & 0xFFFFU) == 0xABCDU);
    CHECK((active & 0xFFFFU) == 0x8001U);
    const auto activeOut = proto::unpackHeartbeatAck(active);
    REQUIRE(activeOut.has_value());
    CHECK(activeOut->backendAvailable);
    CHECK(activeOut->totalActiveControllers == 255U);
    CHECK(activeOut->epoch == 0xABCDU);
    CHECK(activeOut->activeBitmap == 0x8001U);
}
