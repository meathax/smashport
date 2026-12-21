// Global leaderboard replay playback: walks a decoded replay proof (replay_proof.hpp) one
// frame at a time for the player, which feeds each frame's recorded controls to its own
// coupled machine exactly where the original run sampled them. The run is deterministic
// from power-on, so the picture and sound are the original game's. Frames before the
// scored game began (boot, attract, earlier games) are "cued": run unseen as fast as the
// machine allows, then the game plays at the arcade rate from shortly before its start.
// Platform neutral; the Windows player owns the machine, input routing and drawing.
#pragma once
#include "stv/host/replay_proof.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace stv::host {

// Viewing only. Ruleset 32 changed tank cannonball velocity (the Ruleset 22 shot fix now
// applies), so no Widescreen run from before it replays here. Ruleset 33 plays identically
// to 32 (presentation-only companion palette and asset fixes).
constexpr bool compatible_full_rules(int rules) {
    return rules == kWidescreenRuleset || (kWidescreenRuleset == 33 && rules == 32);
}

// Earlier rules whose runs without companions still replay. Check the entire power-on
// history, including games before the displayed score.
constexpr bool compatible_solo_rules(int) {
    return false;
}

inline bool can_watch_replay(const ReplayProof::Decoded& proof, bool wide) {
    if (proof.version < 2 || proof.wide != wide) return false;
    if (!wide || compatible_full_rules(proof.ruleset)) return true;
    return compatible_solo_rules(proof.ruleset) &&
           std::none_of(proof.setup.begin(), proof.setup.end(), [](const auto& e) { return e.companions() != 0; });
}

class ReplayPlayback {
public:
    struct Info {
        std::string name, board;
        std::uint64_t score = 0, id = 0;
        int rank = 0, kills = -1, deaths = -1, character = -1;
        bool verified = false;
    };
    struct Cursor {
        std::size_t seg = 0;
        std::uint32_t used = 0;
        std::uint64_t frame = 0;
        bool valid = false;
    };
    enum class HudMode { Full, Minimal, Hidden };
    // A room of the recorded game, found as playback first reaches it: the timeline shows
    // these as chapter marks and PREVIOUS / NEXT ROOM seek between them.
    struct Chapter {
        std::uint64_t frame = 0;   // frames played when the room began
        int circuit = 0, wave = 0;
    };

    // Lead-in shown before the recorded game start (about two seconds: coin and start).
    static constexpr std::uint64_t kLeadFrames = 120;
    // Retail Smash T.V. vertical refresh in millihertz (54.70684 Hz).
    static constexpr std::uint64_t kArcadeMHz = 54707;
    // Rolling rewind bookmark interval (~10 seconds of arcade time).
    static constexpr std::uint64_t kBookmarkInterval = 547;

    void start(ReplayProof::Decoded proof, Info info) {
        proof_ = std::move(proof);
        info_ = std::move(info);
        cue_ = proof_.meta.game_start > kLeadFrames ? proof_.meta.game_start - kLeadFrames : 0;
        cue_ = std::min<std::uint64_t>(cue_, proof_.frames);
        active_ = true;
        mark_ = {};
        p2_seen_ = false;
        for (const auto& seg : proof_.segments) {
            if (seg.p2 != 0) { p2_seen_ = true; break; }
        }
        speed_idx_ = kNormalSpeed;
        slow_phase_ = 0;
        chapters_.clear();
        rewind();
    }
    // Back to power-on (the owner resets the machine too). Speed and HUD settings are kept.
    void rewind() {
        seg_ = 0;
        used_ = 0;
        frame_ = 0;
        finished_ = false;
        menu_open_ = false;
        menu_sel_ = 0;
        slow_phase_ = 0;
        last_input_ = {};
        seeking_ = false;
        seek_room_ = false;
        place(0);
    }
    void stop() {
        active_ = false; proof_ = {}; info_ = {}; finished_ = menu_open_ = false;
        speed_idx_ = kNormalSpeed; slow_phase_ = 0; mark_ = {};
        last_input_ = {}; p2_seen_ = false;
        hud_ = HudMode::Full; show_inputs_ = true;
        chapters_.clear(); seeking_ = seek_room_ = false; place(0);
    }

    // Cue point bookmark: the owner snapshots its machine when the cue completes and
    // marks the position here, so WATCH AGAIN resumes from the snapshot instead of
    // re-simulating everything from power-on.
    bool at_cue_point() const { return active_ && frame_ == cue_ && frame_ > 0; }
    void mark_cue_point() { if (at_cue_point()) mark_ = {seg_, used_, frame_, true}; }
    bool has_cue_point() const { return mark_.valid; }
    bool seek_cue_point() { return seek_to(mark_); }

    // Arbitrary snapshot cursor (used for cue-point restart and rolling -10s rewind bookmarks).
    Cursor cursor() const { return {seg_, used_, frame_, active_}; }
    bool seek_to(const Cursor& c) {
        if (!active_ || !c.valid || c.frame > proof_.frames || c.seg > proof_.segments.size()) return false;
        if (c.seg < proof_.segments.size() && c.used > proof_.segments[c.seg].frames) return false;
        const bool was_seeking = seeking_, was_room = seek_room_;
        const std::uint64_t target = seek_target_;
        rewind();
        seg_ = c.seg;
        used_ = c.used;
        frame_ = c.frame;
        place(frame_);
        seeking_ = was_seeking; seek_room_ = was_room; seek_target_ = target;
        return true;
    }

    // ---- Game setup: the difficulty and AI companion roster in force for the frame about to be
    // played (NORMAL, all zero: none). The owner gives it to its machine before every frame;
    // snapshots carry the companions' state.
    const ReplayProof::SetupEvent& setup() const { return setup_; }
    const ReplayProof::Roster& roster() const { return setup_.roster; }
    std::uint8_t difficulty() const { return setup_.difficulty; }
    bool has_companions() const {
        for (const auto& e : proof_.setup) if (e.companions()) return true;
        return false;
    }

    // ---- Seeking: the owner restores its nearest earlier snapshot (seek_to), names the frame
    // count to land on, then plays unseen frames in small slices until frame() reaches it.
    void seek(std::uint64_t target) {
        seek_target_ = std::clamp<std::uint64_t>(target, std::min<std::uint64_t>(cue_ + 1, proof_.frames), proof_.frames);
        seeking_ = active_ && seek_target_ != frame_;
        seek_room_ = false;
    }
    // Play on unseen until the room changes (NEXT ROOM past the last known chapter).
    void seek_next_room() {
        if (const auto known = next_room_frame()) { seek(known); return; }
        seek_target_ = proof_.frames;
        seeking_ = active_ && frame_ < proof_.frames;
        seek_room_ = seeking_;
    }
    bool finding_room() const { return seek_room_; }
    std::uint64_t timeline_frame(unsigned percent) const {
        return cue_ + std::max<std::uint64_t>(1, shown_frames() * std::min(percent, 100u) / 100);
    }
    void end_seek() { seeking_ = seek_room_ = false; }
    bool seeking() const { return seeking_; }
    std::uint64_t seek_target() const { return seek_target_; }
    double seek_progress(std::uint64_t from) const {
        return seek_target_ > from ? double(std::min(frame_, seek_target_) - std::min(frame_, from)) / double(seek_target_ - from) : 1.0;
    }

    // ---- Room chapters. The owner reports the live game's room after every frame it plays.
    void note_room(int circuit, int wave) {
        const int room = circuit * 64 + wave;
        if (frame_ <= cue_ || wave <= 0 || circuit < 0 || room == room_) return;
        room_ = room;
        if (frame_ > cue_ && (chapters_.empty() || frame_ > chapters_.back().frame)) {
            chapters_.push_back({frame_, circuit, wave});
            if (seek_room_) seek_target_ = frame_;   // the next frame boundary ends the seek
        }
    }
    const std::vector<Chapter>& chapters() const { return chapters_; }
    // The chapter the playhead is in (-1 before the first).
    int chapter_index() const {
        int at = -1;
        for (std::size_t i = 0; i < chapters_.size() && chapters_[i].frame <= frame_; ++i) at = int(i);
        return at;
    }
    std::string chapter_label() const {
        const int at = chapter_index();
        if (at < 0) return "";
        return "CIRCUIT " + std::to_string(chapters_[std::size_t(at)].circuit + 1) + "  ROOM " + std::to_string(chapters_[std::size_t(at)].wave);
    }
    // PREVIOUS ROOM: this room's start, or the room before when the playhead is within ~3 s of it.
    std::uint64_t previous_room_frame() const {
        const int at = chapter_index();
        if (at < 0) return cue_ + 1;
        if (frame_ > chapters_[std::size_t(at)].frame + 160 || at == 0) return chapters_[std::size_t(at)].frame;
        return chapters_[std::size_t(at - 1)].frame;
    }
    // NEXT ROOM when it is already known; 0 when playback has not reached it yet.
    std::uint64_t next_room_frame() const {
        const int at = chapter_index();
        return std::size_t(at + 1) < chapters_.size() ? chapters_[std::size_t(at + 1)].frame : 0;
    }

    bool active() const { return active_; }
    bool cueing() const { return active_ && frame_ < cue_; }
    bool finished() const { return finished_; }
    double cue_progress() const { return cue_ ? double(std::min(frame_, cue_)) / double(cue_) : 1.0; }
    std::uint64_t frame() const { return frame_; }
    std::uint64_t frames() const { return proof_.frames; }
    std::uint64_t cue() const { return cue_; }   // frames played unseen before the shown part
    std::uint64_t remaining() const { return proof_.frames > frame_ ? proof_.frames - frame_ : 0; }
    std::uint64_t shown_frames() const { return proof_.frames > cue_ ? proof_.frames - cue_ : 0; }
    std::uint64_t elapsed_frames() const { return frame_ > cue_ ? frame_ - cue_ : 0; }
    // Played share of the shown part (after the cue).
    double progress() const {
        const std::uint64_t shown = shown_frames();
        return shown ? double(elapsed_frames()) / double(shown) : 1.0;
    }
    const Info& info() const { return info_; }
    const ReplayProof::Decoded& proof() const { return proof_; }
    int character(int p) const {
        const int c = proof_.meta.character[std::size_t(p & 1)];
        if (c > 0) return c;
        if ((p & 1) == 0 && proof_.meta.outfit[0] == 0 && info_.character > 0) return info_.character;
        return c;
    }
    int outfit(int p) const { return proof_.meta.outfit[std::size_t(p & 1)]; }
    const ReplayProof::Segment& last_input() const { return last_input_; }
    bool p2_active_seen() const { return p2_seen_; }

    static std::string format_time(std::uint64_t frames) {
        const std::uint64_t total_sec = (frames * 1000) / kArcadeMHz;
        const std::uint64_t mins = total_sec / 60;
        const std::uint64_t secs = total_sec % 60;
        char buf[24];
        std::snprintf(buf, sizeof buf, "%02llu:%02llu",
                      static_cast<unsigned long long>(mins), static_cast<unsigned long long>(secs));
        return buf;
    }

    // The controls of the next frame; false once every recorded frame has been played.
    bool next(ReplayProof::Segment& out) {
        while (seg_ < proof_.segments.size() && used_ >= proof_.segments[seg_].frames) { ++seg_; used_ = 0; }
        if (!active_ || seg_ >= proof_.segments.size()) { finished_ = active_; return false; }
        while (event_ < proof_.setup.size() && proof_.setup[event_].frame <= frame_) setup_ = proof_.setup[event_++];
        out = proof_.segments[seg_];
        last_input_ = out;
        if (out.p2 != 0) p2_seen_ = true;
        ++used_;
        ++frame_;
        return true;
    }

    // Playback speed: 0.25X and 0.5X slow motion (one frame every 4 or 2 ticks), 1X, 2X, 4X, 8X or 16X.
    // At >1X, extra frames run unseen and only the last frame of each group is drawn and heard.
    static constexpr int kSpeedCount = 7, kNormalSpeed = 2;
    int speed_index() const { return speed_idx_; }
    bool slow_motion() const { return speed_idx_ < kNormalSpeed; }
    int speed() const {
        static constexpr int kSteps[kSpeedCount] = {1, 1, 1, 2, 4, 8, 16};
        return kSteps[speed_idx_];
    }
    const char* speed_tag() const {
        static constexpr const char* kTags[kSpeedCount] = {"0.25X", "0.5X", "1X", "2X", "4X", "8X", "16X"};
        return kTags[speed_idx_];
    }
    void cycle_speed() { speed_idx_ = (speed_idx_ + 1) % kSpeedCount; slow_phase_ = 0; }
    bool step_speed(int delta) {
        const int next = std::clamp(speed_idx_ + (delta < 0 ? -1 : 1), 0, kSpeedCount - 1);
        if (next == speed_idx_) return false;
        speed_idx_ = next;
        slow_phase_ = 0;
        return true;
    }
    // Called once per arcade tick while playing; returns false on the held ticks of slow motion.
    bool should_advance_tick() {
        if (!slow_motion()) return true;
        const int hold = speed_idx_ == 0 ? 4 : 2;
        slow_phase_ = (slow_phase_ + 1) % hold;
        return slow_phase_ == 1;
    }

    // Broadcast HUD & live twin-stick input display toggles (presentation only).
    HudMode hud_mode() const { return hud_; }
    void cycle_hud_mode() {
        hud_ = hud_ == HudMode::Full ? HudMode::Minimal : hud_ == HudMode::Minimal ? HudMode::Hidden : HudMode::Full;
    }
    bool show_inputs() const { return show_inputs_; }
    void toggle_inputs() { show_inputs_ = !show_inputs_; }

    // START menu during playback. When the replay has ended, the first row is WATCH AGAIN.
    // A finished replay that is not the board's #1 also offers the next rank up.
    enum class Choice { None, Continue, Speed, PrevRoom, NextRoom, JumpBack, JumpAhead, Inputs, Hud, Restart, NextRank, Exit };
    bool menu_open() const { return menu_open_; }
    int menu_selected() const { return menu_sel_; }
    int menu_rows() const { return finished_ ? (info_.rank > 1 ? 3 : 2) : 10; }
    const char* menu_label(int row) const {
        static constexpr const char* kSpeed[kSpeedCount] = {
            "SPEED  0.25X", "SPEED  0.5X", "SPEED  1X", "SPEED  2X", "SPEED  4X", "SPEED  8X", "SPEED  16X"
        };
        switch (choice(row)) {
        case Choice::Continue: return "CONTINUE";
        case Choice::Speed: return kSpeed[speed_idx_];
        case Choice::PrevRoom: return "PREVIOUS ROOM";
        case Choice::NextRoom: return "NEXT ROOM";
        case Choice::JumpAhead: return "JUMP AHEAD 10S";
        case Choice::NextRank: return "WATCH THE NEXT RANK UP";
        case Choice::JumpBack: return "JUMP BACK 10S";
        case Choice::Inputs: return show_inputs_ ? "INPUT DISPLAY  ON" : "INPUT DISPLAY  OFF";
        case Choice::Hud:
            return hud_ == HudMode::Full ? "HUD  FULL" : hud_ == HudMode::Minimal ? "HUD  MINIMAL" : "HUD  HIDDEN";
        case Choice::Restart: return "WATCH AGAIN";
        case Choice::Exit: return "EXIT REPLAY";
        case Choice::None: break;
        }
        return "";
    }
    void open_menu() { menu_open_ = true; menu_sel_ = 0; }
    void close_menu() { if (!finished_) menu_open_ = false; }
    void move(int delta) { const int n = menu_rows(); menu_sel_ = (menu_sel_ + n + (delta < 0 ? -1 : 1)) % n; }
    Choice confirm() const { return choice(menu_sel_); }
    void finish() { finished_ = true; menu_open_ = true; menu_sel_ = 0; }

private:
    Choice choice(int row) const {
        static constexpr Choice kPlaying[10] = {
            Choice::Continue, Choice::Speed, Choice::PrevRoom, Choice::NextRoom, Choice::JumpBack, Choice::JumpAhead,
            Choice::Inputs, Choice::Hud, Choice::Restart, Choice::Exit
        };
        static constexpr Choice kEnded[3] = {Choice::Restart, Choice::NextRank, Choice::Exit};
        if (row < 0 || row >= menu_rows()) return Choice::None;
        if (!finished_) return kPlaying[row];
        return info_.rank > 1 ? kEnded[row] : row == 0 ? Choice::Restart : Choice::Exit;
    }
    // Roster and room for a playhead placed at `frame` (the next frame to play).
    void place(std::uint64_t frame) {
        setup_ = {};
        event_ = 0;
        while (event_ < proof_.setup.size() && proof_.setup[event_].frame < frame) setup_ = proof_.setup[event_++];
        room_ = -1;
        for (const auto& c : chapters_)
            if (c.frame <= frame) room_ = c.circuit * 64 + c.wave;
    }

    ReplayProof::Decoded proof_;
    Info info_;
    std::size_t seg_ = 0;
    std::uint32_t used_ = 0;
    std::uint64_t frame_ = 0, cue_ = 0;
    bool active_ = false, finished_ = false, menu_open_ = false;
    int menu_sel_ = 0, speed_idx_ = 1;
    int slow_phase_ = 0;
    std::size_t event_ = 0;            // next setup event
    ReplayProof::SetupEvent setup_{};  // setup in force
    std::vector<Chapter> chapters_;
    int room_ = -1;
    bool seeking_ = false, seek_room_ = false;
    std::uint64_t seek_target_ = 0;
    HudMode hud_ = HudMode::Full;
    bool show_inputs_ = true;
    ReplayProof::Segment last_input_{};
    bool p2_seen_ = false;
    Cursor mark_;
};

}  // namespace stv::host
