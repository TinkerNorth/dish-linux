// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Wire constants for the Moonlight (GameStream) host protocol spoken by
// Sunshine, Apollo and Wolf. Values follow the protocol documentation and host
// implementation of Wolf (MIT, games-on-whales/wolf): docs/modules/protocols
// and src/moonlight-protocol/moonlight/control.hpp. Where the two disagree the
// source is authoritative (TERMINATION is 0x0109 on the wire, not the 0x0100
// the overview page lists).

#pragma once

#include <cstdint>

namespace dish::moonproto {

// Fixed TCP ports. Everything else (RTSP, control, RTP) is dynamic: RTSP comes
// out of the launch response, the stream ports out of RTSP SETUP.
inline constexpr int kDefaultHttpPort = 47989;
inline constexpr int kDefaultHttpsPort = 47984;

// mDNS services discovered concurrently (D-98).
inline constexpr const char* kMdnsService = "_nvstream._tcp.local.";
inline constexpr const char* kPunktfunkMdnsService = "_punktfunk._udp.local.";

// Detected GameStream/Moonlight host software identity (D-98).
enum class HostVendor : std::uint8_t {
    Unknown,
    Sunshine,
    Apollo,
    Vibepollo,
    Wolf,
    Punktfunk,
};

inline constexpr const char* hostVendorToken(HostVendor v) noexcept {
    switch (v) {
    case HostVendor::Apollo:
        return "apollo";
    case HostVendor::Vibepollo:
        return "vibepollo";
    case HostVendor::Sunshine:
        return "sunshine";
    case HostVendor::Wolf:
        return "wolf";
    case HostVendor::Punktfunk:
        return "punktfunk";
    case HostVendor::Unknown:
        break;
    }
    return "moonlight";
}

// ServerCodecModeSupport bitmask values (clean-room wire contract).
inline constexpr std::uint32_t kCodecModeH264 = 0x00000001U;
inline constexpr std::uint32_t kCodecModeHevc = 0x00000100U;
inline constexpr std::uint32_t kCodecModeHevcHdr10 = 0x00000200U;
inline constexpr std::uint32_t kCodecModeAv1 = 0x00010000U;
inline constexpr std::uint32_t kCodecModeAv1Hdr10 = 0x00020000U;
inline constexpr std::uint32_t kCodecModeH264_444 = 0x00040000U;
inline constexpr std::uint32_t kCodecModeHevc444 = 0x00080000U;
inline constexpr std::uint32_t kCodecModeHevc10_444 = 0x00100000U;
inline constexpr std::uint32_t kCodecModeAv1_444 = 0x00200000U;
inline constexpr std::uint32_t kCodecModeAv1_10_444 = 0x00400000U;

// Encryption bitmask (x-ss-general.encryptionEnabled).
inline constexpr std::uint32_t kEncControlV2 = 0x01U;
inline constexpr std::uint32_t kEncVideo = 0x02U;
inline constexpr std::uint32_t kEncAudio = 0x04U;

// Surround audio info packed fields: (channelMask << 16) | (channels << 8) | 0x02 (5ms).
inline constexpr std::uint32_t kSurroundInfoStereo = 196610U; // 0x0003 << 16 | 2
inline constexpr std::uint32_t kSurroundInfo51 = 4128774U;    // 0x003F << 16 | 6
inline constexpr std::uint32_t kSurroundInfo71 = 104792072U;  // 0x063F << 16 | 8

// ── Control-stream packet types (outer, and decrypted inner) ─────────────────
// All little-endian on the wire.
inline constexpr std::uint16_t kPktEncrypted = 0x0001;
// TERMINATION is 0x0109 in Wolf's control.hpp, the type Wolf acts on; the
// GFE-era control-specs.adoc says 0x0100 and a Sunshine host still sends that
// one, so the decoder reads both and the client sends Wolf's.
inline constexpr std::uint16_t kPktTermination = 0x0109;
inline constexpr std::uint16_t kPktTerminationLegacy = 0x0100;
inline constexpr std::uint16_t kPktHdrMode = 0x010E;
inline constexpr std::uint16_t kPktPeriodicPing = 0x0200;
inline constexpr std::uint16_t kPktInputData = 0x0206;
inline constexpr std::uint16_t kPktInvalidateRefFrames = 0x0301;
inline constexpr std::uint16_t kPktRequestIdr = 0x0302;
inline constexpr std::uint16_t kPktRumbleData = 0x010B;
inline constexpr std::uint16_t kPktRumbleTriggers = 0x5500;
inline constexpr std::uint16_t kPktMotionEvent = 0x5501;
inline constexpr std::uint16_t kPktRgbLed = 0x5502;         // H->C RGB LED
inline constexpr std::uint16_t kPktFrameFecStatus = 0x5502; // C->H FEC/LTR status
inline constexpr std::uint16_t kPktAdaptiveTriggers = 0x5503;
inline constexpr std::uint16_t kPktPlayerLeds = 0x5504;

// Graceful-quit reason, stored big-endian in the TERMINATION payload.
inline constexpr std::uint32_t kTerminateReasonGraceful = 0x80030023;

// ── INPUT_DATA input types (u32, little-endian on the wire) ──────────────────
inline constexpr std::uint32_t kInputKeyboardDown = 0x00000003;
inline constexpr std::uint32_t kInputKeyboardUp = 0x00000004;
inline constexpr std::uint32_t kInputMouseMoveAbs = 0x00000005;
inline constexpr std::uint32_t kInputMouseMoveRel = 0x00000007;
inline constexpr std::uint32_t kInputMouseButtonDown = 0x00000008;
inline constexpr std::uint32_t kInputMouseButtonUp = 0x00000009;
inline constexpr std::uint32_t kInputMouseScroll = 0x0000000A;
inline constexpr std::uint32_t kInputControllerMulti = 0x0000000C;
inline constexpr std::uint32_t kInputUtf8Text = 0x00000017;
inline constexpr std::uint32_t kInputMultiTouch = 0x55000001;
inline constexpr std::uint32_t kInputPen = 0x55000002;
inline constexpr std::uint32_t kInputMouseHScroll = 0x55000003;
inline constexpr std::uint32_t kInputControllerArrival = 0x55000004;
inline constexpr std::uint32_t kInputControllerTouch = 0x55000005;
inline constexpr std::uint32_t kInputControllerMotion = 0x55000006;
inline constexpr std::uint32_t kInputControllerBattery = 0x55000007;

// ── CONTROLLER_ARRIVAL types (the "device to emulate" picker) ────────────────
inline constexpr std::uint8_t kControllerTypeUnknown = 0x00;
inline constexpr std::uint8_t kControllerTypeXbox = 0x01;
inline constexpr std::uint8_t kControllerTypePs = 0x02;
inline constexpr std::uint8_t kControllerTypeNintendo = 0x03;

// "Match the pad" — resolved against the bound input source before the wire, so
// it never travels. 0xFF and not 0x00: 0x00 is CONTROLLER_TYPE_UNKNOWN, a real
// wire value the host reads as "you decide", which is a different promise.
inline constexpr std::uint8_t kControllerTypeAuto = 0xFF;

// ── CONTROLLER_ARRIVAL capability bitfield ───────────────────────────────────
inline constexpr std::uint8_t kCapAnalogTriggers = 0x01;
inline constexpr std::uint8_t kCapRumble = 0x02;
inline constexpr std::uint8_t kCapTriggerRumble = 0x04;
inline constexpr std::uint8_t kCapTouchpad = 0x08;
inline constexpr std::uint8_t kCapAccelerometer = 0x10;
inline constexpr std::uint8_t kCapGyro = 0x20;
inline constexpr std::uint8_t kCapBattery = 0x40;
inline constexpr std::uint8_t kCapRgbLed = 0x80;

// ── CONTROLLER_MULTI button flags (effective = flags | (flags2 << 16)) ───────
inline constexpr std::uint32_t kBtnDpadUp = 0x0001;
inline constexpr std::uint32_t kBtnDpadDown = 0x0002;
inline constexpr std::uint32_t kBtnDpadLeft = 0x0004;
inline constexpr std::uint32_t kBtnDpadRight = 0x0008;
inline constexpr std::uint32_t kBtnStart = 0x0010;
inline constexpr std::uint32_t kBtnBack = 0x0020;
inline constexpr std::uint32_t kBtnLeftStick = 0x0040;
inline constexpr std::uint32_t kBtnRightStick = 0x0080;
inline constexpr std::uint32_t kBtnLeftButton = 0x0100;
inline constexpr std::uint32_t kBtnRightButton = 0x0200;
inline constexpr std::uint32_t kBtnHome = 0x0400;
inline constexpr std::uint32_t kBtnA = 0x1000;
inline constexpr std::uint32_t kBtnB = 0x2000;
inline constexpr std::uint32_t kBtnX = 0x4000;
inline constexpr std::uint32_t kBtnY = 0x8000;
inline constexpr std::uint32_t kBtnPaddle1 = 0x010000;
inline constexpr std::uint32_t kBtnPaddle2 = 0x020000;
inline constexpr std::uint32_t kBtnPaddle3 = 0x040000;
inline constexpr std::uint32_t kBtnPaddle4 = 0x080000;
inline constexpr std::uint32_t kBtnTouchpad = 0x100000;
inline constexpr std::uint32_t kBtnMisc = 0x200000;

// 0x0800 is named in neither Wolf's table nor its control.hpp: it has no XINPUT
// assignment, and the satellite's protocol 2 spends it on the DualSense
// mic-mute STATE, which a GameStream host would misread. The button map has no
// row for it and the advert leaves it out, so a host sees no hole a frame could
// fill.
inline constexpr std::uint32_t kBtnReservedMicMute = 0x0800;

// The support_button_flags a standard pad advertises in CONTROLLER_ARRIVAL: the
// 16-bit legacy word (dpad, Start/Back, sticks, shoulders, Home, ABXY) less the
// mic-mute bit. A host logs it back as supportedButtonFlags [0000F7FF]; the
// three Dish clients advertise this one value so a host cannot see three
// different pads.
inline constexpr std::uint32_t kStandardButtons =
    kBtnDpadUp | kBtnDpadDown | kBtnDpadLeft | kBtnDpadRight | kBtnStart | kBtnBack |
    kBtnLeftStick | kBtnRightStick | kBtnLeftButton | kBtnRightButton | kBtnHome | kBtnA | kBtnB |
    kBtnX | kBtnY;

// ── CONTROLLER_TOUCH event types (control.hpp TOUCH_EVENT_TYPE) ──────────────
// Shared by the touchscreen, pen and controller-touchpad surfaces. Only the
// three a two-finger pad can produce are modelled; HOVER and the pen-only
// values have no source here.
inline constexpr std::uint8_t kTouchEventDown = 0x01;
inline constexpr std::uint8_t kTouchEventUp = 0x02;
inline constexpr std::uint8_t kTouchEventMove = 0x03;

// ── CONTROLLER_MOTION types (also carried by the host's MOTION_EVENT) ────────
inline constexpr std::uint8_t kMotionAcceleration = 0x01;
inline constexpr std::uint8_t kMotionGyroscope = 0x02;

// ── CONTROLLER_BATTERY states ────────────────────────────────────────────────
inline constexpr std::uint8_t kBatteryStateUnknown = 0x00;
inline constexpr std::uint8_t kBatteryNotPresent = 0x01;
inline constexpr std::uint8_t kBatteryDischarging = 0x02;
inline constexpr std::uint8_t kBatteryCharging = 0x03;
inline constexpr std::uint8_t kBatteryNotCharging = 0x04;
inline constexpr std::uint8_t kBatteryFull = 0x05;
inline constexpr std::uint8_t kBatteryPercentageUnknown = 0xFF;

} // namespace dish::moonproto
