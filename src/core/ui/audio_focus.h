#pragma once

// Which cell may be heard. At most one: every cell starts muted; the sound
// button of a muted cell lets that cell be heard and mutes the one heard
// before; the button of the cell being heard mutes it again (then none is).

namespace ww::ui {

class AudioFocus
{
public:
    // The sound button of `cellId` was pressed.
    void toggle(int cellId) noexcept { heard_ = heard_ == cellId ? 0 : cellId; }
    // The cell stopped or is gone: when it comes back it is muted.
    void forget(int cellId) noexcept
    {
        if (heard_ == cellId)
            heard_ = 0;
    }
    bool muted(int cellId) const noexcept { return cellId != heard_; }
    int heard() const noexcept { return heard_; } // 0: every cell is muted

private:
    int heard_ = 0;
};

} // namespace ww::ui
