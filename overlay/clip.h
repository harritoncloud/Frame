#pragma once
#include "canvas.h"
#include <condition_variable>
#include <deque>

// Shows a file of the gallery: the graphics card decodes the pictures, Windows the sound. The work is done by
// threads of its own, so that neither the menu nor a recording ever waits for it.
class ClipPlayer {
public:
    struct Status {
        enum State { Closed, Opening, Open, Failed } state = Closed;
        bool playing = false;
        bool sound = false, voice = false;   // whether there is any, and whether the voice can be left out
        Ticks position = 0, length = 0;
        int width = 0, height = 0;           // of the picture, 0 while it is not known
        bool odd = false;                    // some of it is not understood here: another kind of sound, or colours for bright monitors
    };
    struct Span {                            // a part of the clip
        Ticks from = 0, to = 0;
        bool operator==(const Span&) const = default;
    };

    explicit ClipPlayer(std::function<void()> news);  // told from other threads that there is something new to see
    ~ClipPlayer();
    void open(const std::wstring& path, bool still, Graphics& graphics, Ticks from = 0, bool play = true);
    void close();
    void follow(std::vector<Span> parts);    // only these are played, one after the other without a pause. They are in their order. None: the whole clip
    void play(bool on);                      // at the end of the clip it starts over
    void seek(Ticks to, bool dragging = false);  // while dragging it stays silent, and any picture on the way there is welcome
    void setVolume(float volume) { volume_ = volume; }  // 0 to 1
    void setVoice(bool on) { voice_ = on; }
    Status status(Ticks at = now());

    // For the thread that draws. The picture that is due at this moment, null while there is none.
    // After close() it is still the last one, so that it can fade away.
    ID2D1Bitmap* picture(Graphics& graphics, Ticks at = now());
    Ticks next();                            // when picture() will have a new one, as far as the clock knows
    Ticks shown() const { return shown_.slot && shown_.slot->opened == opened_ ? shown_.slot->time : -1; }  // when the one begins that picture() has given
    int number(Ticks time);                  // the picture that begins then, counted from 0
    void drawn();                            // what was drawn with it is on its way to the card
    void forget();                           // gives back what picture() holds

    struct Numbers { int64_t decoded = 0, made = 0, shown = 0, late = 0; double toFirst = 0; };  // the last one in ms
    Numbers numbers();
    // Checks listen here, before the volume. The device stays silent then.
    static inline std::function<void(int64_t at, const float* data, int frames, int channels)> heard;

private:
    // A picture on the card. The thread that decodes and the one that draws have devices of their own,
    // and at any time only one of them has the right to use it.
    struct Slot {
        uint64_t opened = 0;
        Ticks time = 0, end = 0;             // while this picture is the right one
        HANDLE shared = nullptr;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<IDXGIKeyedMutex> right;
    };
    struct Shot {
        std::shared_ptr<Slot> slot;
        bool first = false;                  // since a jump: it is shown whatever its time is
    };
    struct Seen {                            // a slot on the side that draws
        std::shared_ptr<Slot> slot;
        ComPtr<ID2D1Bitmap1> bitmap;
        ComPtr<IDXGIKeyedMutex> right;
    };
    struct Card;                             // what the thread of the pictures works with
    class Voice;

    void pictures();
    void showClip(uint64_t opened, const std::wstring& path, Card& card);
    void showStill(uint64_t opened, const std::wstring& path, Card& card);
    void sounds();
    void playSound(uint64_t opened, const std::wstring& path, const Movie& movie);
    static std::shared_ptr<Slot> newSlot(uint64_t opened, Card& card, int width, int height);
    Ticks played(Ticks place) const;         // how much has been played when this place is reached
    Ticks placeOf(Ticks played) const;       // the way back. Where one part follows another, it is the beginning of the second
    Ticks end() const { return parts_.empty() ? length_ : parts_.back().to; }
    Ticks placeAt(Ticks at) const { return runs_ ? placeOf(played(held_) + std::max<Ticks>(0, at - since_)) : held_; }
    void arrange();
    void jump(Ticks to, bool dragging);
    void settle();
    void wake();

    std::function<void()> news_;
    std::mutex lock_;
    std::condition_variable pictureNews_;
    Handle soundNews_;
    bool stop_ = false;

    // What is wanted. Everything here and below belongs to lock_.
    uint64_t opened_ = 0;                    // counts the calls of open() and close()
    std::wstring path_;                      // empty: nothing
    bool still_ = false;
    ComPtr<IDXGIAdapter> adapter_;
    bool playing_ = false;
    uint64_t jumps_ = 0;                     // counts the calls of jump()
    uint64_t work_ = 0;                      // the last one whose picture has to be fetched
    Ticks target_ = 0;
    bool dragging_ = false;
    std::vector<Span> asked_;                // the parts as they were named
    std::atomic<float> volume_ = 1;
    std::atomic<bool> voice_ = true;

    // What is there.
    Status::State state_ = Status::Closed;
    std::shared_ptr<const Movie> movie_;
    Ticks length_ = 0, last_ = 0;            // of the clip, and where its last picture begins
    std::vector<Ticks> times_;               // when each picture begins, one after the other, and when the last one ends
    std::vector<Span> parts_;                // what is played, from the beginning of a picture to that of another. They do not touch
    int width_ = 0, height_ = 0;
    bool hasSound_ = false, hasVoice_ = false, odd_ = false;
    bool settled_ = false;                   // the picture that had to be fetched has come, and those after it are coming
    uint64_t arrived_ = 0;                   // the jump after which the sound may go on
    std::vector<std::shared_ptr<Slot>> free_;
    std::deque<Shot> shots_;                 // ready to be shown
    Numbers numbers_;
    Ticks openedAt_ = 0;

    // The clock. The sound sets it, because the ear notices what the eye does not.
    bool runs_ = false;
    Ticks held_ = 0, since_ = 0;             // the place in the clip at a moment

    // Belongs to the thread that draws.
    std::vector<Seen> seen_;
    Seen shown_;
    std::vector<Seen> left_;                 // were shown until this picture

    std::thread pictureThread_, soundThread_;
};
