import type { MonitorAssignment, PlaybackOptions } from "./types";

/** Mirrors src/config/wallpaper_profile.h's kMinPlaybackSpeed/kMaxPlaybackSpeed — ui_bridge.cpp
 * rejects anything outside this range, so the slider must never produce it. */
export const MIN_PLAYBACK_SPEED = 0.25;
export const MAX_PLAYBACK_SPEED = 2;

/** The speed slider's raw range. Its midpoint is always exactly 1x (#121). */
export const SPEED_SLIDER_MIN = -100;
export const SPEED_SLIDER_MAX = 100;

/**
 * Maps the speed slider's position onto a speed multiplier. The midpoint (0) is normal speed;
 * dragging left slows down toward MIN_PLAYBACK_SPEED, right speeds up toward
 * MAX_PLAYBACK_SPEED. Each half is geometric rather than linear, so equal-sized drags feel like
 * equal-sized changes either side of 1x (0.25x→0.5x→1x reads as evenly as 1x→1.41x→2x), and
 * the result is snapped to 0.05x so the label shows tidy values.
 */
export function sliderPositionToSpeed(position: number): number {
  const clamped = Math.min(
    SPEED_SLIDER_MAX,
    Math.max(SPEED_SLIDER_MIN, position),
  );
  const fraction = clamped / SPEED_SLIDER_MAX;
  const bound = fraction < 0 ? MIN_PLAYBACK_SPEED : MAX_PLAYBACK_SPEED;
  const raw = Math.pow(bound, Math.abs(fraction));
  const snapped = Math.round(raw * 20) / 20;
  return Math.min(MAX_PLAYBACK_SPEED, Math.max(MIN_PLAYBACK_SPEED, snapped));
}

/** Inverse of sliderPositionToSpeed (before its snapping) — where to place the thumb for a
 * saved speed. */
export function speedToSliderPosition(speed: number): number {
  if (!Number.isFinite(speed) || speed <= 0) return 0;
  const clamped = Math.min(
    MAX_PLAYBACK_SPEED,
    Math.max(MIN_PLAYBACK_SPEED, speed),
  );
  if (clamped === 1) return 0;
  const bound = clamped < 1 ? MIN_PLAYBACK_SPEED : MAX_PLAYBACK_SPEED;
  const fraction = Math.log(clamped) / Math.log(bound);
  return Math.round((clamped < 1 ? -fraction : fraction) * SPEED_SLIDER_MAX);
}

/** "1x", "0.75x", "1.5x" — trailing zeros dropped. */
export function formatSpeed(speed: number): string {
  return `${Number(speed.toFixed(2))}x`;
}

export const DEFAULT_PLAYBACK_SPEED = 1;

/** The PlaybackOptions part of a non-"none" assignment, for passing to the bridge. */
export function playbackOptionsOf(
  assignment: Exclude<MonitorAssignment, { kind: "none" }>,
): PlaybackOptions {
  return {
    fpsCap: assignment.fpsCap,
    volume: assignment.volume,
    muted: assignment.muted,
    playbackSpeed: assignment.playbackSpeed,
  };
}
