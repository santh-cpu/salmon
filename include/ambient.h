#pragma once

// Tracks the room's background level and tells whether a frame is clearly
// above it. This replaces a fixed dB noise gate: it has no absolute threshold,
// so a quiet low string still registers in a quiet room, while steady hum, fan
// noise or a faint residual tone become part of the "floor" and are ignored.
class AmbientTracker {
  static constexpr double ACTIVE_MARGIN_DB = 6.0;
  // Slow upward creep so the floor can follow a room that gets louder.
  static constexpr double RISE_DB_PER_FRAME = 0.023; // ~1 dB/s at 43 hops/s

  double floorDb_ = 0.0;
  bool init_ = false;

public:
  // Call once per hop with the frame level; true when it is above ambient.
  bool update(double db) {
    if (!init_ || db < floorDb_) {
      floorDb_ = db;
      init_ = true;
    } else {
      floorDb_ += RISE_DB_PER_FRAME;
    }
    return db > floorDb_ + ACTIVE_MARGIN_DB;
  }
  double floorDb() const { return floorDb_; }
};
