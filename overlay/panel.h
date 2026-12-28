#pragma once
#include "clip.h"
#include "controls.h"
#include "hud.h"
#include "library.h"
#include "nvidia.h"

// What the menu shows. Collected anew for every picture.
struct PanelData {
    EngineStatus engine;
    Library::List clips;
    std::vector<SoundDevice> microphones;
    int monitors = 1;
    int screenWidth = 1920, screenHeight = 1080;  // of the monitor that is captured
    double refresh = 60;
    uint64_t freeBytes = 0;
    bool counting = true;                          // Windows tells this user of the frames of games
    bool view = true;                              // NVIDIA's service is there and knows a few more figures
    bool codecs[3] = {true, true, true};
    bool taken[kHotkeys] = {};                     // keys that another program holds
    bool explorers[kHotkeys] = {};                 // those of them that can be taken from Windows
    float microphoneLevel = 0;
    ClipPlayer::Status clip;                       // the file of the gallery that is being looked at
    NvidiaState nvidia;                            // of the monitor on which the menu is
    Rect statistics, room;                         // where they are on the screen now, and where their upper left corner can be
};

// The program around the menu.
class PanelHost {
public:
    virtual const Settings& settings() = 0;
    virtual PanelData look() = 0;
    virtual ID2D1Bitmap* preview(const ClipFile& file) = 0;  // null while there is none
    virtual void change(const Settings& settings) = 0;
    virtual void record() = 0;
    virtual void saveReplay() = 0;
    virtual void play(const ClipFile& file, bool cut) = 0;   // in the program that can cut
    virtual void reveal(const ClipFile& file) = 0;
    virtual void remove(const ClipFile& file) = 0;
    virtual void openFolder() = 0;
    virtual void chooseFolder() = 0;
    virtual void allowCounting() = 0;
    virtual void listen(bool on) = 0;                        // to the microphone, for its level
    virtual void grabKeys(bool on) = 0;                      // the hotkeys rest while a new one is chosen
    virtual void takeKeys(int key) = 0;                      // from Windows
    virtual void close() = 0;
    // The file that is being looked at. False if it is not there any more.
    virtual bool watch(const ClipFile& file, Ticks from = 0, bool play = true) = 0;
    virtual void leave() = 0;
    virtual ID2D1Bitmap* picture() = 0;                      // null while there is none
    virtual void run(bool on) = 0;
    virtual void seek(Ticks to, bool dragging) = 0;
    virtual void voice(bool on) = 0;
    // What NVIDIA's driver is set to.
    virtual void watchNvidia(bool on) = 0;                   // while its page is seen
    virtual void setNvidia(const NvidiaSettings& settings) = 0;
    virtual void keepMode(bool keep) = 0;                    // the new resolution
protected:
    ~PanelHost() = default;
};

// The menu.
class Panel final : public Controls {
public:
    enum class Page { Capture, Gallery, Interface, Nvidia, Settings, Count };
    enum class Tab { Video, Keys, Files, Menu, Count };
    enum class Card { Display, Color, Games, Count };
    static constexpr float kMinWidth = 640, kMinHeight = 400;
    // How many pixels one unit has: more on a finer monitor, though not in proportion, so that it covers less of it.
    static float scale(float screenWidth, float screenHeight, int percent) {
        return std::min({(0.5f + screenHeight / 2160) * percent / 100, screenWidth / (kMinWidth + 20), screenHeight / (kMinHeight + 20)});
    }

    explicit Panel(PanelHost& host) : host_(host), page_((Page)host.settings().panelPage), tab_((Tab)host.settings().panelTab), card_((Card)host.settings().panelCard) {}
    void opened();                               // just as it was closed: the same page and place, and a clip waits where it was stopped
    void opened(Page page, Tab tab = Tab::Video);  // anew
    void closed();
    void frame(Canvas& canvas, float width, float height, Ticks time) override;
    bool settle() override;
    bool key(int code, int modifiers) override;
    Rect area() const { return window_; }

private:
    bool covered() const override { return box_.id && boxRect_.has(x_, y_); }
    bool quiet() const override { return box_.id; }  // the words would lie on the open box
    using Controls::hint;
    void hint(const std::wstring& text) { hint(row_, text); }  // for the latest row
    bool line(uint32_t id, Rect r, const std::wstring& label, bool selected, wchar_t symbol);
    void fps(const char* id, const std::wstring& label);
    Rect box(Rect r, const std::wstring& title);

    void arrange();
    void window();
    void tabs(Rect r);
    void capture(Rect r);
    void latest(Rect r);
    void gallery(Rect r);
    void clips(Rect in);
    void clip(Rect in);                          // one of them, and what can be done with it
    void cinema(float part);                     // the same over the whole screen, or on the way there
    void screen(uint32_t id, Rect r, Rect active, bool free);
    // The arrows at both sides of it.
    struct Way { const ClipFile* to = nullptr; Rect r; Touch touch; };
    using Ways = std::array<Way, 2>;
    const ClipFile* beside(int way) const;       // the file before (-1) or after (1) this one in the gallery, null at the ends
    Ways ways(Rect around, float width, float height, float gap);
    void draw(const Ways& ways, float opacity);
    void go(int way);
    void transport(Rect r);
    Rect fitted(Rect room);
    void watch(ClipFile file, bool stay = false);  // stay: as large as the one before
    void leave();
    bool clipKey(int code);
    void overlay(Rect r);
    void nvidia(Rect r);
    void settings(Rect r);
    // A page with chapters of its own. Their list is on the left, the open one beside it.
    struct Chapter { const wchar_t* name; wchar_t sign; };
    int book(const char* name, const char* list, Rect r, const std::vector<Chapter>& chapters, int open, const std::function<void(int)>& rows);
    void statistics();                           // can be dragged while the menu is open
    void corner();
    void more();
    bool thumbnail(uint32_t id, const ClipFile& file, Rect r, bool tools);

    // A column of groups, and the rows in them: the name on the left, the control on the right, a gear at the end.
    void column(uint32_t id, Rect r, const Rows& rows);
    void group(const std::wstring& title);
    void groupEnd();
    float row(const std::wstring& label, bool enabled = true, float height = 26);  // returns the middle
    Rect control(float middle, float height = 20) const;
    void gear(const char* id, float width, Rows rows);
    void rowTick(const char* id, const std::wstring& label, bool& value, bool enabled = true);
    void rowTick(const char* id, const std::wstring& label, bool& value, const char* list, const Parts& parts);
    void rowDrop(const char* id, const std::wstring& label, const Names& labels, const std::vector<int>& values, int& value, bool enabled = true);
    void rowPick(const char* id, const std::wstring& label, Names labels, std::vector<int> values, int& value, bool enabled = true);  // it may be none of them
    void rowCorner(const char* id, int& value, bool enabled = true);
    void rowSlider(const char* id, const std::wstring& label, int& value, int low, int high, int step, const Format& text, bool enabled = true);
    void rowKey(int key, const std::wstring& label);
    void rowColor(const char* id, const std::wstring& label, int& value);
    void rowButton(uint32_t id, const std::wstring& label, int key, bool enabled, Rows action);
    bool rowAction(const char* id, const std::wstring& label, bool enabled = true);  // a button where the others have their control
    void picker(int& value);
    void microphone();
    void video();
    void keys();
    void files();
    void menu();
    void display();
    void colors();
    void games();
    VideoShape shape() const { return shapeOf(s_.video(), data_.screenWidth, data_.screenHeight, data_.refresh); }
    int megabits() const;
    void grab(int key);

    PanelHost& host_;
    PanelData data_;
    Settings s_;
    NvidiaSettings n_;
    Page page_;
    Tab tab_;
    Card card_;
    Rect window_;
    bool moving_ = false;                        // the whole window
    float grabX_ = 0, grabY_ = 0;
    std::vector<Rect> groupsDrawn_;              // everywhere else the window can be taken

    std::map<uint32_t, float> heights_;
    // A small box above the page, with more of a control. The one that has been closed is still on its way out.
    struct Box { uint32_t id = 0; Rect at; float width = 0; Rows rows; bool seen = false; };
    Box box_, gone_;
    Rect boxRect_;
    void boxRows(Rect r, const Rows& rows, float part, bool left);

    std::wstring filter_, sure_;                 // the game that is shown in the gallery, the clip that the next click deletes
    Ticks sureUntil_ = 0;
    ClipFile viewed_;
    bool viewing_ = false, full_ = false, voice_ = true;
    bool asleep_ = false;                        // it was open when the menu was closed, and nobody has looked at it since
    Ticks left_ = 0;                             // the place in it at that time
    Rect stage_;                                 // where its picture is in the window
    Ticks sought_ = -1, pictureClicked_ = 0;     // where the timeline has been dragged to
    Ticks stirredAt_ = 0;                        // when the user has moved or pressed something
    int grabbing_ = -1;                          // the hotkey that is being chosen
    std::wstring grabHint_;
    bool listening_ = false, watching_ = false;  // to the microphone, NVIDIA's driver
    float hue_ = 0, saturation_ = 0, brightness_ = 0;  // of the colour that is being chosen
    Rect content_, row_;                         // where the rows go, and the latest one
    float top_ = 0, groupTop_ = 0;
    uint32_t columnId_ = 0, groupId_ = 0;
    int groups_ = 0;
};
