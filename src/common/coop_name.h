#pragma once

#include <atomic>
#include <mutex>
#include <string>

namespace input {

// The window thread delivers text in typing order. Only the menu thread
// applies the result to the player profile or the room being created.
class CoopNameEditor {
public:
    enum Action { Left, Right, Home, End, Delete, Backspace, SelectAll, Accept, Cancel };
    enum Result { Editing, Saved, Discarded };
    struct View { Result result; std::string text; };

    bool active() const { return open; }
    void begin(const std::string& value) {
        std::lock_guard lock(mutex);
        text=value.substr(0,limit);
        caret=text.size();
        selected=false;
        result=Editing;
        open=true;
    }
    void reset() {
        std::lock_guard lock(mutex);
        open=false;
    }
    void type(unsigned c) {
        if(c>='a' && c<='z') c-='a'-'A';
        if(!(c>='A' && c<='Z') && !(c>='0' && c<='9') && c!='-' && c!='_' && c!=' ') return;
        std::lock_guard lock(mutex);
        if(!open || result!=Editing) return;
        if(selected) clearSelection();
        if(text.size()<limit) text.insert(caret++,1,char(c));
    }
    void act(Action action) {
        std::lock_guard lock(mutex);
        if(!open || result!=Editing) return;
        switch(action) {
        case SelectAll: selected=!text.empty(); return;
        case Home: caret=0; break;
        case End: caret=text.size(); break;
        case Left: if(selected) caret=0; else if(caret) --caret; break;
        case Right: if(selected) caret=text.size(); else if(caret<text.size()) ++caret; break;
        case Delete: if(selected) clearSelection(); else text.erase(caret,1); break;
        case Backspace: if(selected) clearSelection(); else if(caret) text.erase(--caret,1); break;
        case Accept: result=Saved; break;
        case Cancel: result=Discarded; break;
        }
        selected=false;
    }
    View read() {
        std::lock_guard lock(mutex);
        if(!open) return {Discarded,{}};
        if(result==Editing) {
            auto display=text;
            if(selected) display="_"+display+"_";
            else display.insert(caret,1,'_');
            return {Editing,display};
        }
        open=false;
        std::string name;
        for(char c:text) {
            if(c==' ' && (name.empty() || name.back()==' ')) continue;
            name+=c;
        }
        if(!name.empty() && name.back()==' ') name.pop_back();
        return {result,name};
    }

private:
    void clearSelection() { text.clear(); caret=0; selected=false; }
    static constexpr size_t limit=12;
    std::atomic<bool> open{false};
    std::mutex mutex;
    Result result=Editing;
    std::string text;
    size_t caret=0;
    bool selected=false;
};

inline CoopNameEditor coopName;
} // namespace input
