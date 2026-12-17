import { describe, expect, it } from "vitest";
import {
  MAX_PLAYBACK_SPEED,
  MIN_PLAYBACK_SPEED,
  SPEED_SLIDER_MAX,
  SPEED_SLIDER_MIN,
  formatSpeed,
  playbackOptionsOf,
  sliderPositionToSpeed,
  speedToSliderPosition,
} from "./playback";

describe("sliderPositionToSpeed", () => {
  it("puts normal speed at the slider's midpoint", () => {
    expect(sliderPositionToSpeed(0)).toBe(1);
  });

  it("reaches the minimum and maximum speeds at the slider's ends", () => {
    expect(sliderPositionToSpeed(SPEED_SLIDER_MIN)).toBe(MIN_PLAYBACK_SPEED);
    expect(sliderPositionToSpeed(SPEED_SLIDER_MAX)).toBe(MAX_PLAYBACK_SPEED);
  });

  it("slows down left of center and speeds up right of center", () => {
    expect(sliderPositionToSpeed(-50)).toBe(0.5);
    expect(sliderPositionToSpeed(50)).toBeCloseTo(1.4, 5);
  });

  it("never leaves the range the native side accepts", () => {
    for (let position = -150; position <= 150; position += 1) {
      const speed = sliderPositionToSpeed(position);
      expect(speed).toBeGreaterThanOrEqual(MIN_PLAYBACK_SPEED);
      expect(speed).toBeLessThanOrEqual(MAX_PLAYBACK_SPEED);
    }
  });

  it("is monotonic across the whole slider", () => {
    let previous = 0;
    for (
      let position = SPEED_SLIDER_MIN;
      position <= SPEED_SLIDER_MAX;
      position += 1
    ) {
      const speed = sliderPositionToSpeed(position);
      expect(speed).toBeGreaterThanOrEqual(previous);
      previous = speed;
    }
  });
});

describe("speedToSliderPosition", () => {
  it("round-trips through sliderPositionToSpeed", () => {
    for (const speed of [0.25, 0.5, 0.75, 1, 1.25, 1.5, 2]) {
      expect(sliderPositionToSpeed(speedToSliderPosition(speed))).toBeCloseTo(
        speed,
        1,
      );
    }
  });

  it("centers an invalid speed", () => {
    expect(speedToSliderPosition(0)).toBe(0);
    expect(speedToSliderPosition(Number.NaN)).toBe(0);
  });
});

describe("formatSpeed", () => {
  it("drops trailing zeros", () => {
    expect(formatSpeed(1)).toBe("1x");
    expect(formatSpeed(0.75)).toBe("0.75x");
    expect(formatSpeed(1.5)).toBe("1.5x");
  });
});

describe("playbackOptionsOf", () => {
  it("extracts only the playback fields", () => {
    expect(
      playbackOptionsOf({
        kind: "single",
        wallpaperId: "a",
        fpsCap: 30,
        volume: 40,
        muted: true,
        playbackSpeed: 1.5,
      }),
    ).toEqual({ fpsCap: 30, volume: 40, muted: true, playbackSpeed: 1.5 });
  });
});
