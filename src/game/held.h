#pragma once

// A value of the game's that the mod holds at something else. Game thread only.
namespace tmem::game
{
    template <class T>
    class Held
    {
    public:
        // Call it again and again while it's held. A value the game wrote since the last call is the new one to go back
        // to.
        void Set(T* at, T value)
        {
            if (!at)
                return;
            Take(at);
            *at = written_ = value;
        }

        // The same, as a multiple of the game's own value.
        void Scale(T* at, T scale)
        {
            if (!at)
                return;
            Take(at);
            *at = written_ = original_ * scale;
        }

        // Puts the game's value back, unless the game wrote its own over ours.
        void Release(T* at)
        {
            if (at && held_ && *at == written_)
                *at = original_;
            held_ = false;
        }

    private:
        void Take(T* at)
        {
            if (!held_ || *at != written_)
                original_ = *at;
            held_ = true;
        }

        bool held_ = false;
        T original_{};
        T written_{};
    };
}
