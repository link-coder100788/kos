// vi: a screen editor, in C++.
//
//     vi [+N | +/pattern | +] [file]
//
// Normal mode
//   move      h j k l  w b e ge W B E gE  0 ^ $ |  gg G  H M L  { }  %
//             f F t T ; ,  / ? n N * #  'a `a '' ``  + - Enter _
//             arrows, Home, End, Page Up/Down, Backspace, Space
//   change    i a I A o O  x X s S C D  r R  J gJ  ~  p P  u ^R  .
//             ^A ^X (add to the number under the cursor)  &  (again :s)
//   operators d c y < > g~ gu gU, with any motion or text object (iw aw
//             iW aW is as ip ap i( a( i[ a[ i{ a{ i< a< i" a" i' a' i`
//             a`), or doubled for lines (dd cc yy >> << g~~ guu gUU)
//   visual    v V, then moves, o (other end), d x y c s < > ~ u U J r :,
//             gv (again)
//   other     "x (register: a-z, A-Z appends, 0-9, ", _)  ma (mark)
//             qa ... q (record) @a @@ (play)  ZZ ZQ  ^G  ^L
//             scroll ^F ^B ^D ^U ^E ^Y  zt zz zb (z<CR> z. z-)
//   counts work on moves, operators and most commands (3dw, d3w, 5j, 2p)
//
// Insert mode: Esc (or ^C), Backspace, Del, Enter, Tab, ^W, ^U, ^V
// (literally), ^R x (a register), ^T ^D (indent), arrows, Home, End.
//
// Ex commands, with an optional range (N . $ % 'a /pat/ ?pat? and +N -N,
// as A,B; '<,'> is the visual selection):
//   :w [file]  :w!  :q  :q!  :wq  :x  :e [file]  :e!  :r file  :f
//   :N  :d [x]  :y [x]  :pu [x]  :j  :> :<  :m N  :t N (:co)  :k a
//   :s/pat/rep/[gi]  :&  :g/pat/cmd  :v/pat/cmd  :norm keys
//   :set nu ai ic et list ws ts=N sw=N (no... to turn off; :set shows)
// Patterns are POSIX basic regular expressions, with \< \> \+ \? \|.
//
// Run with stdin not a terminal, it reads keys from it (a script, as in
// the kernel's tests) and quits when they run out.

#include <algorithm>
#include <climits>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include <wctype.h>

namespace {

// ---- keys ----------------------------------------------------------------------

// A key is a Unicode code point (an ASCII control character for Ctrl+X),
// a byte that isn't UTF-8 (RAW_BYTE + it), or one of these.
enum : int {
    K_UP = 0x110000,
    K_DOWN,
    K_LEFT,
    K_RIGHT,
    K_HOME,
    K_END,
    K_PGUP,
    K_PGDN,
    K_DEL,
    K_INS,
    RAW_BYTE = 0x120000,
};
constexpr int ESC = 27;
constexpr int ctrl(char c) { return c & 0x1f; }
bool is_enter(int k) { return k == '\r' || k == '\n'; }
bool is_backspace(int k) { return k == 127 || k == ctrl('h'); }
bool is_special(int k) { return k >= K_UP && k < RAW_BYTE; }

std::string utf8(int k) {
    std::string s;
    if (k >= RAW_BYTE) {
        s += char(k - RAW_BYTE);
    } else if (k < 0x80) {
        s += char(k);
    } else if (k < 0x800) {
        s += char(0xc0 | k >> 6);
        s += char(0x80 | (k & 0x3f));
    } else if (k < 0x10000) {
        s += char(0xe0 | k >> 12);
        s += char(0x80 | (k >> 6 & 0x3f));
        s += char(0x80 | (k & 0x3f));
    } else if (k < 0x110000) {
        s += char(0xf0 | k >> 18);
        s += char(0x80 | (k >> 12 & 0x3f));
        s += char(0x80 | (k >> 6 & 0x3f));
        s += char(0x80 | (k & 0x3f));
    }
    return s;
}

bool is_cont(unsigned char c) { return (c & 0xc0) == 0x80; }

// The code point at s[i] (or RAW_BYTE + the byte), and its length in n.
int decode(std::string_view s, size_t i, int* n) {
    unsigned char c = s[i];
    int len = c < 0x80 ? 1 : c >= 0xf0 && c < 0xf8 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 0;
    if (len == 0 || i + len > s.size()) {
        *n = 1;
        return RAW_BYTE + c;
    }
    int cp = len == 1 ? c : c & (0x7f >> len);
    for (int k = 1; k < len; k++) {
        if (!is_cont(s[i + k])) {
            *n = 1;
            return RAW_BYTE + c;
        }
        cp = cp << 6 | (s[i + k] & 0x3f);
    }
    *n = len;
    return cp;
}

std::vector<int> keys_of(std::string_view s) {
    std::vector<int> keys;
    for (size_t i = 0; i < s.size();) {
        int n;
        keys.push_back(decode(s, i, &n));
        i += n;
    }
    return keys;
}

// ---- the terminal --------------------------------------------------------------

volatile sig_atomic_t resized = 0;

class Terminal {
public:
    int rows = 24, cols = 80;
    bool tty = false;

    void start() {
        tty = isatty(0) && tcgetattr(0, &saved_) == 0;
        if (tty) {
            termios t = saved_;
            t.c_iflag &= ~(BRKINT | ICRNL | INLCR | IGNCR | INPCK | ISTRIP | IXON);
            t.c_oflag &= ~OPOST;
            t.c_cflag |= CS8;
            t.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
            t.c_cc[VMIN] = 1;
            t.c_cc[VTIME] = 0;
            tcsetattr(0, TCSAFLUSH, &t);
            struct sigaction sa {};
            sa.sa_handler = [](int) { resized = 1; };
            sigaction(SIGWINCH, &sa, nullptr);
        }
        started_ = true;
        write("\x1b[?1049h\x1b[H\x1b[2J");
        query_size();
    }

    void stop() {
        if (!started_) return;
        started_ = false;
        write("\x1b[?25h\x1b[m\x1b[?1049l");
        if (tty) tcsetattr(0, TCSAFLUSH, &saved_);
    }

    void query_size() {
        winsize ws {};
        if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_col > 0) {
            rows = ws.ws_row;
            cols = ws.ws_col;
        } else {
            if (const char* r = getenv("LINES"); r && atoi(r) > 0) rows = atoi(r);
            if (const char* c = getenv("COLUMNS"); c && atoi(c) > 0) cols = atoi(c);
        }
        rows = std::max(rows, 3);
        cols = std::max(cols, 20);
    }

    void write(std::string_view s) {
        while (!s.empty()) {
            ssize_t n = ::write(1, s.data(), s.size());
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return;
            s.remove_prefix(n);
        }
    }

    // The next key, decoding escape sequences and UTF-8. -1 at the end of
    // the input; -2 if the window was resized (until it's redrawn).
    int key() {
        int c = byte(-1);
        if (c < 0) return c;
        if (c == ESC) return escape();
        if (c < 0x80) return c;
        // UTF-8: the rest of the character.
        std::string s(1, char(c));
        int want = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
        while ((int)s.size() < want) {
            int d = byte(50);
            if (d < 0 || !is_cont(d)) {
                if (d >= 0) pending_.push_front(d);
                break;
            }
            s += char(d);
        }
        int n;
        int k = decode(s, 0, &n);
        for (size_t i = s.size(); i-- > (size_t)n;) pending_.push_front((unsigned char)s[i]);
        return k;
    }

private:
    termios saved_ {};
    bool started_ = false;
    std::deque<int> pending_;

    // One byte, waiting at most timeout_ms (forever if < 0): -1 if none
    // came (or the input ended), -2 if the window was resized.
    int byte(int timeout_ms) {
        if (!pending_.empty()) {
            int b = pending_.front();
            pending_.pop_front();
            return b;
        }
        for (;;) {
            if (resized && timeout_ms < 0) return -2;
            if (timeout_ms >= 0) {
                pollfd p { 0, POLLIN, 0 };
                int r = poll(&p, 1, timeout_ms);
                if (r == 0) return -1;
                if (r < 0 && errno == EINTR) continue;
            }
            unsigned char b;
            ssize_t n = read(0, &b, 1);
            if (n == 1) return b;
            if (n < 0 && errno == EINTR) {
                if (resized && timeout_ms < 0) return -2;
                continue;
            }
            return -1;
        }
    }

    // After ESC: a key's escape sequence, or ESC itself. Bytes that turn
    // out not to be a sequence are given back, so a script's "\x1bO"
    // (Esc, then open a line) still works.
    int escape() {
        // Esc alone waits this long for more; a sequence's bytes come
        // together, but over a slow link (ssh) maybe not quite.
        int a = byte(50);
        if (a < 0) return ESC;
        if (a != '[' && a != 'O') {
            pending_.push_front(a);
            return ESC;
        }
        int b = byte(100);
        if (b < 0) {
            pending_.push_front(a);
            return ESC;
        }
        switch (b) {
        case 'A': return K_UP;
        case 'B': return K_DOWN;
        case 'C': return K_RIGHT;
        case 'D': return K_LEFT;
        case 'H': return K_HOME;
        case 'F': return K_END;
        }
        if (a == '[' && b >= '0' && b <= '9') {
            std::string num(1, char(b));
            int d;
            while ((d = byte(100)) >= 0 && ((d >= '0' && d <= '9') || d == ';')) num += char(d);
            if (d == '~') {
                switch (atoi(num.c_str())) {
                case 1: case 7: return K_HOME;
                case 4: case 8: return K_END;
                case 2: return K_INS;
                case 3: return K_DEL;
                case 5: return K_PGUP;
                case 6: return K_PGDN;
                }
            }
            return ESC;
        }
        pending_.push_front(b);
        pending_.push_front(a);
        return ESC;
    }
};

Terminal term;

// ---- the editor ----------------------------------------------------------------

struct Pos {
    int y = 0, x = 0;
    bool operator==(const Pos&) const = default;
    bool operator<(const Pos& o) const { return y != o.y ? y < o.y : x < o.x; }
};

struct Register {
    std::string text;
    bool lines = false;
};

// One replacement of lines [y, y + before.size()) by `after`.
struct Edit {
    int y;
    std::vector<std::string> before, after;
};

// What one command changed, for u and ^R.
struct Change {
    std::vector<Edit> edits;
    Pos cursor;
    long id;
};

// What a motion covers, from the cursor.
struct Range {
    Pos a, b;
    bool lines = false;      // whole lines
    bool inclusive = false;  // b's character is in it
};

enum class Mode { Normal, Insert, Replace, Visual, VisualLine };

// Thrown to abandon a command (a bad key, a failed motion).
struct Fail {};

class Editor {
public:
    void open(const std::string& name, const std::string& start);
    void run();

private:
    std::vector<std::string> lines_ { "" };
    Pos cur_;
    int want_col_ = 0;  // the column j and k aim for (INT_MAX: the end)
    int top_ = 0, left_ = 0;
    Mode mode_ = Mode::Normal;
    std::string file_;
    std::string msg_;
    bool msg_error_ = false;

    // Options (:set).
    bool number_ = false, autoindent_ = true, ignorecase_ = false, expandtab_ = false;
    bool list_ = false, wrapscan_ = true;
    int tabstop_ = 8, shiftwidth_ = 8;

    std::map<int, Register> regs_;
    std::map<int, Pos> marks_;

    std::vector<Change> undo_, redo_;
    std::optional<Change> open_change_;
    int change_depth_ = 0;
    long next_id_ = 1, saved_id_ = 0;

    // :g marks lines, which edits must keep in step.
    std::vector<char> gmarks_;

    std::string last_search_;
    bool last_search_fwd_ = true;
    int last_find_ = 0, last_find_char_ = 0;
    std::string last_sub_pat_, last_sub_rep_, last_sub_flags_;
    bool have_sub_ = false;

    Pos visual_start_;
    std::optional<std::pair<Pos, Pos>> last_visual_;
    bool last_visual_lines_ = false;

    // Keys queued to be read before the terminal's (., @, :normal), and
    // whether running out of them means Esc (in :normal) rather than
    // reading the terminal.
    std::deque<int> feed_;
    int feed_only_ = 0;
    // The keys of the command going on, and of the last change (.).
    std::vector<int> cmd_keys_, dot_keys_;
    int dot_count_ = 0;
    bool is_change_ = false;
    // Recording a macro (q).
    int recording_ = 0;
    std::vector<int> macro_;
    int last_macro_ = 0;

    std::vector<std::string> frame_;
    bool full_redraw_ = true;
    std::map<char, std::vector<std::string>> history_;
    bool quit_ = false;
    // No lines at all (an empty file, or every line deleted), though one
    // empty line shows: written, it's an empty file.
    bool no_lines_ = false;

    // ---- text ----
    int nlines() const { return (int)lines_.size(); }
    const std::string& line(int y) const { return lines_[y]; }
    int len(int y) const { return (int)lines_[y].size(); }
    int next_char(int y, int x) const {
        const std::string& s = lines_[y];
        if (x >= (int)s.size()) return (int)s.size();
        x++;
        while (x < (int)s.size() && is_cont(s[x])) x++;
        return x;
    }
    int prev_char(int y, int x) const {
        const std::string& s = lines_[y];
        if (x <= 0) return 0;
        x--;
        while (x > 0 && is_cont(s[x])) x--;
        return x;
    }
    int last_char(int y) const { return len(y) ? prev_char(y, len(y)) : 0; }
    int first_nonblank(int y) const {
        const std::string& s = lines_[y];
        int x = 0;
        while (x < (int)s.size() && (s[x] == ' ' || s[x] == '\t')) x++;
        return x < (int)s.size() ? x : last_char(y);
    }
    int char_at(Pos p) const {
        if (p.x >= len(p.y)) return '\n';
        int n;
        return decode(lines_[p.y], p.x, &n);
    }
    // 0: blank (and the end of a line), 1: a word's, 2: punctuation.
    int kind(Pos p, bool big) const {
        int c = char_at(p);
        if (c == ' ' || c == '\t' || c == '\n') return 0;
        if (big) return 1;
        return (c < 0x80 && (isalnum(c) || c == '_')) || c >= 0x80 ? 1 : 2;
    }
    std::string indent_of(int y) const {
        const std::string& s = lines_[y];
        size_t n = 0;
        while (n < s.size() && (s[n] == ' ' || s[n] == '\t')) n++;
        return s.substr(0, n);
    }
    // The screen column where byte x of line y starts.
    int col_of(int y, int x) const {
        const std::string& s = lines_[y];
        int col = 0;
        for (int i = 0; i < x && i < (int)s.size(); i = next_char(y, i)) col += width_at(s, i, col);
        return col;
    }
    int width_at(const std::string& s, int i, int col) const {
        unsigned char c = s[i];
        if (c == '\t') return list_ ? 2 : tabstop_ - col % tabstop_;
        if (c < 32 || c == 127) return 2;
        return 1;
    }
    // The byte in line y at screen column col (or the last one before it).
    int x_at_col(int y, int col) const {
        const std::string& s = lines_[y];
        int c = 0, x = 0;
        while (x < (int)s.size()) {
            int w = width_at(s, x, c);
            if (c + w > col) break;
            c += w;
            x = next_char(y, x);
        }
        return x;
    }

    // ---- editing (everything goes through replace) ----
    void replace(int y, int n, std::vector<std::string> with);
    void set_line(int y, std::string s) { replace(y, 1, { std::move(s) }); }
    Pos insert_text(Pos p, std::string_view text);
    void delete_text(Pos a, Pos b);
    std::string get_text(Pos a, Pos b) const;
    void begin_change();
    void end_change();
    void undo();
    void redo();
    bool dirty() const { return (undo_.empty() ? 0 : undo_.back().id) != saved_id_; }

    // ---- moving ----
    void clamp();
    void set_cursor(Pos p, bool keep_col = false);
    bool fwd(Pos& p) const;
    bool back(Pos& p) const;
    Pos word_fwd(Pos p, bool big, bool stop_at_eol) const;
    Pos word_back(Pos p, bool big) const;
    Pos word_end(Pos p, bool big) const;
    Pos word_end_back(Pos p, bool big) const;
    std::optional<Pos> find_char(int cmd, int ch, int count, bool again = false) const;
    std::optional<Pos> match_pair(Pos p) const;
    std::optional<Pos> search(const std::string& pat, bool forward, Pos from, bool wrap);
    std::optional<Range> motion(int k, int count, int op);
    std::optional<Range> text_object(int k, int count);
    void jump_mark() { marks_['\''] = cur_; }

    // ---- commands ----
    int getkey();
    void normal();
    void insert(int count, int how);
    void apply_op(int op, Range r, int reg, int count);
    void yank(int reg, const std::string& text, bool lines, bool deleted);
    std::optional<Register> reg(int r) const;
    void put(int reg, bool after, int count);
    void join(int y, int count, bool spaces);
    void shift(int y1, int y2, int dir);
    void change_case(Pos a, Pos b, int how);
    void add_number(int n);
    void visual(int how);
    std::optional<std::string> prompt(char kind);
    void ex(std::string cmd);
    void ex_one(std::string_view cmd, bool in_global);
    std::optional<int> address(std::string_view& s);
    void substitute(int y1, int y2, std::string_view args);
    void global(int y1, int y2, std::string_view args, bool invert);
    void set_option(std::string_view arg);
    bool read_file(const std::string& name, int at, long* bytes);
    bool write_file(const std::string& name, int y1, int y2);
    void file_info();
    void message(std::string s, bool error = false) {
        msg_ = std::move(s);
        msg_error_ = error;
    }

    // ---- the screen ----
    int text_rows() const { return term.rows - 1; }
    int gutter() const;
    void scroll();
    void draw(std::string_view cmdline = {}, int cmd_col = -1);
    std::string render_line(int y, int width, int sel_a, int sel_b) const;
    std::pair<Pos, Pos> selection() const;
};

// ---- editing ---------------------------------------------------------------------

void Editor::replace(int y, int n, std::vector<std::string> with) {
    std::vector<std::string> before(lines_.begin() + y, lines_.begin() + y + n);
    bool same_size = (int)with.size() == n;
    if (open_change_) {
        auto& edits = open_change_->edits;
        // Typing in a line replaces it again and again: one edit.
        if (!edits.empty() && edits.back().y == y && (int)edits.back().after.size() == n) {
            edits.back().after = with;
        } else {
            edits.push_back({ y, before, with });
        }
    }
    int added = (int)with.size() - n;
    no_lines_ = false;
    lines_.erase(lines_.begin() + y, lines_.begin() + y + n);
    lines_.insert(lines_.begin() + y, with.begin(), with.end());
    if (!gmarks_.empty()) {
        gmarks_.erase(gmarks_.begin() + y, gmarks_.begin() + y + n);
        gmarks_.insert(gmarks_.begin() + y, with.size(), 0);
    }
    if (!same_size) {
        for (auto it = marks_.begin(); it != marks_.end();) {
            Pos& m = it->second;
            if (m.y >= y + n) {
                m.y += added;
            } else if (m.y >= y + (int)with.size()) {
                it = marks_.erase(it);
                continue;
            }
            ++it;
        }
    }
}

Pos Editor::insert_text(Pos p, std::string_view text) {
    std::string head = lines_[p.y].substr(0, p.x), tail = lines_[p.y].substr(p.x);
    std::vector<std::string> out;
    std::string piece = head;
    for (char c : text) {
        if (c == '\n') {
            out.push_back(std::move(piece));
            piece.clear();
        } else {
            piece += c;
        }
    }
    Pos end { p.y + (int)out.size(), (int)piece.size() };
    out.push_back(piece + tail);
    replace(p.y, 1, std::move(out));
    return end;
}

void Editor::delete_text(Pos a, Pos b) {
    if (b < a) std::swap(a, b);
    std::string joined = lines_[a.y].substr(0, a.x) + lines_[b.y].substr(std::min(b.x, len(b.y)));
    replace(a.y, b.y - a.y + 1, { joined });
}

std::string Editor::get_text(Pos a, Pos b) const {
    if (b < a) std::swap(a, b);
    if (a.y == b.y) return lines_[a.y].substr(a.x, b.x - a.x);
    std::string s = lines_[a.y].substr(a.x) + "\n";
    for (int y = a.y + 1; y < b.y; y++) s += lines_[y] + "\n";
    return s + lines_[b.y].substr(0, b.x);
}

void Editor::begin_change() {
    if (change_depth_++ == 0) open_change_ = Change { {}, cur_, 0 };
}

void Editor::end_change() {
    if (--change_depth_ > 0) return;
    if (open_change_ && !open_change_->edits.empty()) {
        open_change_->id = next_id_++;
        undo_.push_back(std::move(*open_change_));
        redo_.clear();
    }
    open_change_.reset();
}

void Editor::undo() {
    if (undo_.empty()) return message("Already at oldest change");
    Change c = std::move(undo_.back());
    undo_.pop_back();
    for (auto it = c.edits.rbegin(); it != c.edits.rend(); ++it)
        replace(it->y, (int)it->after.size(), it->before);
    set_cursor(c.cursor);
    redo_.push_back(std::move(c));
}

void Editor::redo() {
    if (redo_.empty()) return message("Already at newest change");
    Change c = std::move(redo_.back());
    redo_.pop_back();
    for (auto& e : c.edits) replace(e.y, (int)e.before.size(), e.after);
    set_cursor(c.cursor);
    undo_.push_back(std::move(c));
}

// ---- moving ----------------------------------------------------------------------

void Editor::clamp() {
    cur_.y = std::clamp(cur_.y, 0, nlines() - 1);
    bool past_end = mode_ == Mode::Insert || mode_ == Mode::Replace;
    int max = past_end ? len(cur_.y) : last_char(cur_.y);
    cur_.x = std::clamp(cur_.x, 0, std::max(max, 0));
    while (cur_.x > 0 && cur_.x < len(cur_.y) && is_cont(lines_[cur_.y][cur_.x])) cur_.x--;
}

void Editor::set_cursor(Pos p, bool keep_col) {
    cur_ = p;
    clamp();
    if (!keep_col) want_col_ = col_of(cur_.y, cur_.x);
}

// One character on (the end of a line counts as one); false at the end.
bool Editor::fwd(Pos& p) const {
    if (p.x < len(p.y)) {
        p.x = next_char(p.y, p.x);
        return true;
    }
    if (p.y + 1 < nlines()) {
        p = { p.y + 1, 0 };
        return true;
    }
    return false;
}

bool Editor::back(Pos& p) const {
    if (p.x > 0) {
        p.x = prev_char(p.y, p.x);
        return true;
    }
    if (p.y > 0) {
        p = { p.y - 1, len(p.y - 1) };
        return true;
    }
    return false;
}

Pos Editor::word_fwd(Pos p, bool big, bool stop_at_eol) const {
    int k = kind(p, big);
    if (k != 0)
        while (p.x < len(p.y) && kind(p, big) == k) p.x = next_char(p.y, p.x);
    for (;;) {
        if (p.x >= len(p.y)) {
            if (stop_at_eol || p.y + 1 >= nlines()) return p;
            p = { p.y + 1, 0 };
            if (len(p.y) == 0) return p;
            continue;
        }
        if (kind(p, big) != 0) return p;
        p.x = next_char(p.y, p.x);
    }
}

Pos Editor::word_back(Pos p, bool big) const {
    if (!back(p)) return p;
    while (len(p.y) != 0 && (p.x >= len(p.y) || kind(p, big) == 0))
        if (!back(p)) return p;
    if (p.x < len(p.y)) {
        int k = kind(p, big);
        while (p.x > 0 && kind({ p.y, prev_char(p.y, p.x) }, big) == k) p.x = prev_char(p.y, p.x);
    }
    return p;
}

Pos Editor::word_end(Pos p, bool big) const {
    if (!fwd(p)) return p;
    while (p.x >= len(p.y) || kind(p, big) == 0)
        if (!fwd(p)) return p;
    int k = kind(p, big);
    for (int n = next_char(p.y, p.x); n < len(p.y) && kind({ p.y, n }, big) == k; n = next_char(p.y, n)) p.x = n;
    return p;
}

Pos Editor::word_end_back(Pos p, bool big) const {
    int k = kind(p, big);
    if (k != 0)
        while (kind(p, big) == k && p.x < len(p.y))
            if (!back(p)) return p;
    while (len(p.y) != 0 && (p.x >= len(p.y) || kind(p, big) == 0))
        if (!back(p)) return p;
    return p;
}

std::optional<Pos> Editor::find_char(int cmd, int ch, int count, bool again) const {
    Pos p = cur_;
    bool forward = cmd == 'f' || cmd == 't';
    for (int i = 0; i < count; i++) {
        Pos q = p;
        // t and T again (;) mustn't stick on the character next to them.
        if ((cmd == 't' || cmd == 'T') && i == 0 && again) {
            Pos n = q;
            if (forward ? n.x < len(n.y) : n.x > 0) {
                n.x = forward ? next_char(n.y, n.x) : prev_char(n.y, n.x);
                if (char_at(n) == ch) q = n;
            }
        }
        for (;;) {
            if (forward) {
                q.x = next_char(q.y, q.x);
                if (q.x >= len(q.y)) return std::nullopt;
            } else {
                if (q.x == 0) return std::nullopt;
                q.x = prev_char(q.y, q.x);
            }
            if (char_at(q) == ch) break;
        }
        p = q;
    }
    if (cmd == 't') p.x = prev_char(p.y, p.x);
    if (cmd == 'T') p.x = next_char(p.y, p.x);
    return p;
}

std::optional<Pos> Editor::match_pair(Pos p) const {
    static const std::string_view pairs = "()[]{}";
    while (p.x < len(p.y) && pairs.find(lines_[p.y][p.x]) == std::string_view::npos) p.x++;
    if (p.x >= len(p.y)) return std::nullopt;
    size_t i = pairs.find(lines_[p.y][p.x]);
    char open = pairs[i & ~1], close = pairs[i | 1];
    bool forward = (i & 1) == 0;
    int depth = 0;
    do {
        char c = p.x < len(p.y) ? lines_[p.y][p.x] : '\n';
        if (c == open) depth += forward ? 1 : -1;
        if (c == close) depth += forward ? -1 : 1;
        if (depth == 0) return p;
    } while (forward ? fwd(p) : back(p));
    return std::nullopt;
}

// A compiled pattern, freed when it goes.
struct Regex {
    regex_t re;
    bool ok = false;
    std::string error;
    Regex(const std::string& pat, bool icase) {
        int r = regcomp(&re, pat.c_str(), icase ? REG_ICASE : 0);
        ok = r == 0;
        if (!ok) {
            char buf[128];
            regerror(r, &re, buf, sizeof buf);
            error = buf;
        }
    }
    ~Regex() {
        if (ok) regfree(&re);
    }
    // The first match in s at or after `from`: (start, end).
    std::optional<std::pair<int, int>> find(const std::string& s, int from, regmatch_t* groups = nullptr, int ngroups = 0) const {
        regmatch_t m[10];
        if (!groups) {
            groups = m;
            ngroups = 1;
        }
        if (from > (int)s.size()) return std::nullopt;
        int flags = from > 0 ? REG_NOTBOL : 0;
        if (regexec(&re, s.c_str() + from, ngroups, groups, flags) != 0) return std::nullopt;
        for (int i = 0; i < ngroups; i++) {
            if (groups[i].rm_so >= 0) {
                groups[i].rm_so += from;
                groups[i].rm_eo += from;
            }
        }
        return std::pair<int, int> { (int)groups[0].rm_so, (int)groups[0].rm_eo };
    }
};

std::optional<Pos> Editor::search(const std::string& pat, bool forward, Pos from, bool wrap) {
    if (pat.empty()) {
        message("No previous pattern", true);
        return std::nullopt;
    }
    Regex re(pat, ignorecase_);
    if (!re.ok) {
        message("Bad pattern: " + re.error, true);
        return std::nullopt;
    }
    int n = nlines();
    for (int i = 0; i <= n; i++) {
        int y = forward ? (from.y + i) % n : ((from.y - i) % n + n) % n;
        if (i > 0 && !wrap && (forward ? y < from.y : y > from.y)) break;
        const std::string& s = lines_[y];
        if (forward) {
            int start = i == 0 ? next_char(y, from.x) : 0;
            if (i == n) start = 0;
            if (i == 0 && from.x >= len(y)) continue;
            for (int x = start; x <= (int)s.size();) {
                auto m = re.find(s, x);
                if (!m) break;
                if (i == n && m->first > from.x) break;
                return Pos { y, m->first };
            }
        } else {
            std::optional<int> best;
            for (int x = 0; x <= (int)s.size();) {
                auto m = re.find(s, x);
                if (!m) break;
                if (i == 0 && m->first >= from.x) break;
                if (i == n && m->first <= from.x) {
                    x = m->second > m->first ? m->second : m->first + 1;
                    continue;
                }
                best = m->first;
                x = m->second > m->first ? m->second : m->first + 1;
            }
            if (best) return Pos { y, *best };
        }
    }
    message("Pattern not found: " + pat, true);
    return std::nullopt;
}

// Where motion k takes the cursor, count times. `op` is the operator
// waiting for it (0 if none), which changes what w and cw do.
std::optional<Range> Editor::motion(int k, int count, int op) {
    Range r { cur_, cur_ };
    Pos& p = r.b;
    int n = std::max(count, 1);
    auto lines_to = [&](int y) {
        p = { std::clamp(y, 0, nlines() - 1), 0 };
        r.lines = true;
    };
    switch (k) {
    case 'h': case K_LEFT: case ctrl('h'): case 127:
        if (p.x == 0) return std::nullopt;
        for (int i = 0; i < n && p.x > 0; i++) p.x = prev_char(p.y, p.x);
        break;
    case 'l': case K_RIGHT: case ' ':
        if (op == 0 && next_char(p.y, p.x) >= len(p.y)) return std::nullopt;
        for (int i = 0; i < n && p.x < len(p.y); i++) p.x = next_char(p.y, p.x);
        if (op == 0) p.x = std::min(p.x, last_char(p.y));
        break;
    case '0': case K_HOME: p.x = 0; break;
    case '^': p.x = first_nonblank(p.y); break;
    case '$': case K_END:
        p.y = std::min(p.y + n - 1, nlines() - 1);
        p.x = op ? len(p.y) : last_char(p.y);
        r.inclusive = false;
        if (op == 0) want_col_ = INT_MAX;
        return r;
    case '|': p.x = x_at_col(p.y, n - 1); break;
    case 'j': case K_DOWN: case ctrl('n'): case ctrl('j'):
        if (p.y + 1 >= nlines()) return std::nullopt;
        lines_to(p.y + n);
        break;
    case 'k': case K_UP: case ctrl('p'):
        if (p.y == 0) return std::nullopt;
        lines_to(p.y - n);
        break;
    case '+': case '\r':
        if (p.y + 1 >= nlines()) return std::nullopt;
        lines_to(p.y + n);
        p.x = first_nonblank(p.y);
        break;
    case '-':
        if (p.y == 0) return std::nullopt;
        lines_to(p.y - n);
        p.x = first_nonblank(p.y);
        break;
    case '_': lines_to(p.y + n - 1); p.x = first_nonblank(p.y); break;
    case 'G': lines_to(count ? count - 1 : nlines() - 1); p.x = first_nonblank(p.y); break;
    case 'H': lines_to(std::min(top_ + n - 1, nlines() - 1)); p.x = first_nonblank(p.y); break;
    case 'L': lines_to(std::max(std::min(top_ + text_rows(), nlines()) - n, top_)); p.x = first_nonblank(p.y); break;
    case 'M': lines_to(top_ + (std::min(top_ + text_rows(), nlines()) - top_ - 1) / 2); p.x = first_nonblank(p.y); break;
    case 'w': case 'W': {
        bool big = k == 'W';
        // cw on a word is ce.
        if (op == 'c' && kind(p, big) != 0) {
            for (int i = 0; i < n; i++) {
                Pos nx { p.y, next_char(p.y, p.x) };
                bool at_end = nx.x >= len(p.y) || kind(nx, big) != kind(p, big);
                if (!(i == 0 && at_end)) p = word_end(p, big);
            }
            r.inclusive = true;
            break;
        }
        for (int i = 0; i < n; i++) {
            Pos q = word_fwd(p, big, op && i == n - 1);
            if (q == p) break;
            p = q;
        }
        break;
    }
    case 'b': case 'B':
        for (int i = 0; i < n; i++) p = word_back(p, k == 'B');
        break;
    case 'e': case 'E':
        for (int i = 0; i < n; i++) p = word_end(p, k == 'E');
        r.inclusive = true;
        break;
    case 'f': case 'F': case 't': case 'T': {
        int ch = getkey();
        if (ch == ESC) return std::nullopt;
        last_find_ = k;
        last_find_char_ = ch;
        auto q = find_char(k, ch, n);
        if (!q) return std::nullopt;
        p = *q;
        r.inclusive = k == 'f' || k == 't';
        break;
    }
    case ';': case ',': {
        if (!last_find_) return std::nullopt;
        int cmd = last_find_;
        if (k == ',') cmd = cmd == 'f' ? 'F' : cmd == 'F' ? 'f' : cmd == 't' ? 'T' : 't';
        auto q = find_char(cmd, last_find_char_, n, true);
        if (!q) return std::nullopt;
        p = *q;
        r.inclusive = cmd == 'f' || cmd == 't';
        break;
    }
    case '}': case '{': {
        bool down = k == '}';
        int y = p.y;
        for (int i = 0; i < n; i++) {
            int step = down ? 1 : -1;
            while (y + step >= 0 && y + step < nlines() && len(y) == 0) y += step;
            while (y + step >= 0 && y + step < nlines() && len(y) != 0) y += step;
        }
        p = { y, len(y) == 0 ? 0 : (down ? len(y) : 0) };
        if (op == 0) p.x = std::min(p.x, last_char(y));
        break;
    }
    case '%': {
        auto q = match_pair(p);
        if (!q) return std::nullopt;
        p = *q;
        r.inclusive = true;
        break;
    }
    case 'n': case 'N': case '/': case '?': case '*': case '#': {
        std::string pat = last_search_;
        bool forward = last_search_fwd_;
        if (k == '/' || k == '?') {
            auto s = prompt(char(k));
            if (!s) return std::nullopt;
            if (!s->empty()) last_search_ = *s;
            last_search_fwd_ = k == '/';
            pat = last_search_;
            forward = last_search_fwd_;
        } else if (k == '*' || k == '#') {
            Pos a = p;
            if (kind(a, false) != 1) {
                while (a.x < len(a.y) && kind(a, false) != 1) a.x = next_char(a.y, a.x);
                if (a.x >= len(a.y)) return std::nullopt;
            }
            while (a.x > 0 && kind({ a.y, prev_char(a.y, a.x) }, false) == 1) a.x = prev_char(a.y, a.x);
            Pos b = a;
            while (b.x < len(b.y) && kind(b, false) == 1) b.x = next_char(b.y, b.x);
            last_search_ = "\\<" + get_text(a, b) + "\\>";
            last_search_fwd_ = k == '*';
            pat = last_search_;
            forward = last_search_fwd_;
            p = a;
        } else if (k == 'N') {
            forward = !forward;
        }
        for (int i = 0; i < n; i++) {
            auto q = search(pat, forward, p, wrapscan_);
            if (!q) return std::nullopt;
            p = *q;
        }
        if (op == 0) jump_mark();
        break;
    }
    case '\'': case '`': {
        int m = getkey();
        auto it = marks_.find(m == '`' ? '\'' : m);
        if (it == marks_.end()) {
            message("Mark not set", true);
            return std::nullopt;
        }
        Pos target = it->second;
        if (target.y >= nlines()) return std::nullopt;
        if (op == 0) jump_mark();
        p = target;
        if (k == '\'') {
            r.lines = true;
            p.x = first_nonblank(p.y);
        }
        break;
    }
    case 'g': {
        int g = getkey();
        if (g == 'g') {
            lines_to(count ? count - 1 : 0);
            p.x = first_nonblank(p.y);
            if (op == 0) jump_mark();
        } else if (g == 'e' || g == 'E') {
            for (int i = 0; i < n; i++) p = word_end_back(p, g == 'E');
            r.inclusive = true;
        } else if (g == '_') {
            p.y = std::min(p.y + n - 1, nlines() - 1);
            p.x = last_char(p.y);
            while (p.x > 0 && (line(p.y)[p.x] == ' ' || line(p.y)[p.x] == '\t')) p.x--;
            r.inclusive = true;
        } else {
            return std::nullopt;
        }
        break;
    }
    case K_PGDN: case K_PGUP:
        lines_to(p.y + (k == K_PGDN ? 1 : -1) * n * std::max(text_rows() - 2, 1));
        break;
    default:
        if (op && (k == 'i' || k == 'a')) return text_object(k, n);
        return std::nullopt;
    }
    if (k == 'G' || k == 'H' || k == 'L' || k == 'M') {
        if (op == 0) jump_mark();
    }
    // An exclusive motion to the start of a later line stops at the end of
    // the line before (dw on a line's last word doesn't join lines), or
    // is whole lines if it began at or before the first one's text.
    if (op && !r.lines && !r.inclusive && p.y > r.a.y && p.x == 0) {
        size_t text = line(r.a.y).find_first_not_of(" \t");
        if (r.a.x <= (text == std::string::npos ? len(r.a.y) : (int)text)) {
            r.lines = true;
            p.y--;
        } else {
            p = { p.y - 1, len(p.y - 1) };
        }
    }
    return r;
}

// iw aw iW aW is as ip ap, and the bracket and quote ones.
std::optional<Range> Editor::text_object(int k, int count) {
    bool inner = k == 'i';
    int t = getkey();
    Range r { cur_, cur_ };
    Pos p = cur_;
    switch (t) {
    case 'w': case 'W': {
        bool big = t == 'W';
        if (len(p.y) == 0) return std::nullopt;
        int kd = kind(p, big);
        Pos a = p;
        while (a.x > 0 && kind({ a.y, prev_char(a.y, a.x) }, big) == kd) a.x = prev_char(a.y, a.x);
        Pos b = p;
        for (int i = 0; i < count; i++) {
            int kb = kind(b, big);
            while (b.x < len(b.y) && kind(b, big) == kb) b.x = next_char(b.y, b.x);
            if (!inner || i + 1 < count) {
                // The blanks after it (or, with none, before it).
                Pos c = b;
                while (c.x < len(c.y) && kind(c, big) == 0) c.x = next_char(c.y, c.x);
                if (c.x > b.x && !(inner && kb == 0)) b = c;
                else if (!inner && i == 0) {
                    while (a.x > 0 && kind({ a.y, prev_char(a.y, a.x) }, big) == 0) a.x = prev_char(a.y, a.x);
                }
            }
        }
        r.a = a;
        r.b = b;
        return r;
    }
    case 's': {
        // A sentence: to the next ". " (roughly), in the line.
        Pos a = p, b = p;
        const std::string& s = line(p.y);
        int x = p.x;
        while (x > 0 && !(x >= 2 && strchr(".!?", s[x - 2]) && s[x - 1] == ' ')) x--;
        a.x = x;
        x = p.x;
        while (x < len(p.y) && !strchr(".!?", s[x])) x++;
        b.x = std::min(x + 1, len(p.y));
        if (!inner) while (b.x < len(p.y) && s[b.x] == ' ') b.x++;
        r.a = a;
        r.b = b;
        return r;
    }
    case 'p': {
        int y1 = p.y, y2 = p.y;
        bool blank = len(p.y) == 0;
        while (y1 > 0 && (len(y1 - 1) == 0) == blank) y1--;
        for (int i = 0; i < count; i++) {
            if (i > 0) {
                if (y2 + 1 >= nlines()) break;
                y2++;
                blank = len(y2) == 0;
            }
            while (y2 + 1 < nlines() && (len(y2 + 1) == 0) == blank) y2++;
        }
        if (!inner)
            while (y2 + 1 < nlines() && len(y2 + 1) == 0 && !blank) y2++;
        r.a = { y1, 0 };
        r.b = { y2, 0 };
        r.lines = true;
        return r;
    }
    case '"': case '\'': case '`': {
        const std::string& s = line(p.y);
        char q = char(t);
        // The quotes around the cursor, or the first pair after it.
        std::vector<int> at;
        for (int i = 0; i < (int)s.size(); i++)
            if (s[i] == q && (i == 0 || s[i - 1] != '\\')) at.push_back(i);
        for (size_t i = 0; i + 1 < at.size(); i += 2) {
            if (p.x <= at[i + 1]) {
                int a = at[i], b = at[i + 1];
                if (inner) {
                    r.a = { p.y, a + 1 };
                    r.b = { p.y, b };
                } else {
                    int e = b + 1;
                    while (e < (int)s.size() && s[e] == ' ') e++;
                    r.a = { p.y, a };
                    r.b = { p.y, e };
                }
                return r;
            }
        }
        return std::nullopt;
    }
    case '(': case ')': case 'b': case '[': case ']': case '{': case '}': case 'B': case '<': case '>': {
        char open = t == '(' || t == ')' || t == 'b' ? '(' : t == '[' || t == ']' ? '[' : t == '<' || t == '>' ? '<' : '{';
        char close = open == '(' ? ')' : open == '[' ? ']' : open == '<' ? '>' : '}';
        Pos a = p;
        int depth = 0;
        for (int i = 0; i < count; i++) {
            // Back to an unmatched open (the one under the cursor counts).
            for (;;) {
                int c = char_at(a);
                if (c == close && !(a == p && i == 0)) depth++;
                else if (c == open) {
                    if (depth == 0) break;
                    depth--;
                }
                if (!back(a)) return std::nullopt;
            }
            if (i + 1 < count && !back(a)) return std::nullopt;
        }
        auto b = match_pair(a);
        if (!b) return std::nullopt;
        if (inner) {
            Pos s = a;
            fwd(s);
            Pos e = *b;
            // Brackets on lines of their own: the lines between.
            if (s.x >= len(s.y) && s.y < e.y) {
                s = { s.y + 1, 0 };
                if (e.x <= first_nonblank(e.y) && line(e.y).find_first_not_of(" \t") == (size_t)e.x && e.y > s.y) {
                    r.a = s;
                    r.b = { e.y - 1, 0 };
                    r.lines = true;
                    return r;
                }
            }
            r.a = s;
            r.b = e;
        } else {
            r.a = a;
            r.b = *b;
            r.inclusive = true;
        }
        return r;
    }
    }
    return std::nullopt;
}

// ---- registers -------------------------------------------------------------------

void Editor::yank(int reg, const std::string& text, bool lines, bool deleted) {
    if (reg == '_') return;
    Register r { text, lines };
    if (reg >= 'A' && reg <= 'Z') {
        Register& old = regs_[tolower(reg)];
        if ((old.lines || lines) && !old.text.empty()) old.text += "\n";
        old.text += text;
        old.lines = old.lines || lines;
        regs_['"'] = old;
        return;
    }
    if (reg && reg != '"') {
        regs_[reg] = r;
    } else if (deleted) {
        // Deleted lines (or more than a line) shift through 1-9.
        if (lines || text.find('\n') != std::string::npos) {
            for (int i = '9'; i > '1'; i--) {
                if (regs_.count(i - 1)) regs_[i] = regs_[i - 1];
            }
            regs_['1'] = r;
        } else {
            regs_['-'] = r;
        }
    } else {
        regs_['0'] = r;
    }
    regs_['"'] = r;
}

std::optional<Register> Editor::reg(int r) const {
    auto it = regs_.find(r ? tolower(r) : '"');
    if (it == regs_.end()) return std::nullopt;
    return it->second;
}

void Editor::put(int r, bool after, int count) {
    auto rg = reg(r);
    if (!rg || (rg->text.empty() && !rg->lines)) {
        message("Nothing in register " + utf8(r ? r : '"'), true);
        return;
    }
    begin_change();
    if (rg->lines) {
        std::vector<std::string> add;
        std::string text = rg->text;
        for (int i = 0; i < count; i++) {
            size_t s = 0;
            for (;;) {
                size_t e = text.find('\n', s);
                add.push_back(text.substr(s, e == std::string::npos ? e : e - s));
                if (e == std::string::npos) break;
                s = e + 1;
            }
        }
        int y = after ? cur_.y + 1 : cur_.y;
        if (no_lines_) {
            y = 0;
            replace(0, 1, add);
        } else {
            replace(y, 0, add);
        }
        set_cursor({ y, first_nonblank(y) });
    } else {
        std::string text;
        for (int i = 0; i < count; i++) text += rg->text;
        Pos at = cur_;
        if (after && len(at.y) > 0) at.x = next_char(at.y, at.x);
        Pos end = insert_text(at, text);
        if (text.find('\n') != std::string::npos) set_cursor(at);
        else set_cursor({ end.y, prev_char(end.y, end.x) });
    }
    end_change();
}

// ---- changes ---------------------------------------------------------------------

void Editor::join(int y, int count, bool spaces) {
    int n = std::max(count, 2) - 1;
    if (y + 1 >= nlines()) throw Fail {};
    n = std::min(n, nlines() - 1 - y);
    begin_change();
    std::string s = line(y);
    int x = 0;
    for (int i = 1; i <= n; i++) {
        std::string next = line(y + i);
        if (spaces) {
            next.erase(0, next.find_first_not_of(" \t") == std::string::npos ? next.size() : next.find_first_not_of(" \t"));
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
            x = (int)s.size();
            if (!s.empty() && !next.empty() && next[0] != ')') s += ' ';
        } else {
            x = (int)s.size();
        }
        s += next;
    }
    replace(y, n + 1, { s });
    end_change();
    set_cursor({ y, x });
}

void Editor::shift(int y1, int y2, int dir) {
    begin_change();
    for (int y = y1; y <= y2; y++) {
        if (len(y) == 0) continue;
        std::string ind = indent_of(y);
        int col = 0;
        for (char c : ind) col = c == '\t' ? (col / tabstop_ + 1) * tabstop_ : col + 1;
        col = dir > 0 ? (col / shiftwidth_ + 1) * shiftwidth_ : std::max(0, (col - 1) / shiftwidth_ * shiftwidth_);
        std::string out = expandtab_ ? std::string(col, ' ') : std::string(col / tabstop_, '\t') + std::string(col % tabstop_, ' ');
        set_line(y, out + line(y).substr(ind.size()));
    }
    end_change();
}

void Editor::change_case(Pos a, Pos b, int how) {
    begin_change();
    for (int y = a.y; y <= b.y; y++) {
        int from = y == a.y ? a.x : 0, to = y == b.y ? std::min(b.x, len(y)) : len(y);
        std::string s = line(y).substr(0, from);
        for (int x = from; x < to;) {
            int n;
            int c = decode(line(y), x, &n);
            if (c < RAW_BYTE) {
                if (how == '~') c = iswupper(c) ? towlower(c) : towupper(c);
                else if (how == 'u') c = towlower(c);
                else c = towupper(c);
            }
            s += utf8(c);
            x += n;
        }
        s += line(y).substr(to);
        set_line(y, s);
    }
    end_change();
}

void Editor::add_number(int n) {
    const std::string& s = line(cur_.y);
    int x = cur_.x;
    // The number under or after the cursor.
    while (x > 0 && isdigit((unsigned char)s[x]) && isdigit((unsigned char)s[x - 1])) x--;
    if (!isdigit((unsigned char)s[x])) {
        while (x < (int)s.size() && !isdigit((unsigned char)s[x])) x++;
        if (x >= (int)s.size()) throw Fail {};
    }
    int start = x;
    if (start > 0 && s[start - 1] == '-') start--;
    int end = x;
    while (end < (int)s.size() && isdigit((unsigned char)s[end])) end++;
    long long v = strtoll(s.substr(start, end - start).c_str(), nullptr, 10) + n;
    std::string num = std::to_string(v);
    begin_change();
    set_line(cur_.y, s.substr(0, start) + num + s.substr(end));
    end_change();
    set_cursor({ cur_.y, start + (int)num.size() - 1 });
}

void Editor::apply_op(int op, Range r, int rg, int count) {
    Pos a = r.a, b = r.b;
    if (b < a) std::swap(a, b);
    if (r.lines) {
        int y1 = a.y, y2 = b.y;
        std::string text;
        for (int y = y1; y <= y2; y++) text += line(y) + (y < y2 ? "\n" : "");
        switch (op) {
        case 'y':
            yank(rg, text, true, false);
            set_cursor({ y1, r.a.y == y1 ? cur_.x : first_nonblank(y1) }, true);
            break;
        case 'd':
            yank(rg, text, true, true);
            begin_change();
            if (y2 - y1 + 1 >= nlines()) {
                replace(0, nlines(), { "" });
                no_lines_ = true;
            } else {
                replace(y1, y2 - y1 + 1, {});
            }
            end_change();
            set_cursor({ std::min(y1, nlines() - 1), 0 });
            cur_.x = first_nonblank(cur_.y);
            break;
        case 'c': {
            yank(rg, text, true, true);
            std::string ind = autoindent_ ? indent_of(y1) : "";
            begin_change();
            replace(y1, y2 - y1 + 1, { ind });
            mode_ = Mode::Insert;
            set_cursor({ y1, (int)ind.size() });
            insert(1, 0);
            end_change();
            break;
        }
        case '>': case '<':
            for (int i = 0; i < std::max(count, 1); i++) shift(y1, y2, op == '>' ? 1 : -1);
            set_cursor({ y1, first_nonblank(y1) });
            break;
        case '~': case 'u': case 'U':
            change_case({ y1, 0 }, { y2, len(y2) }, op);
            set_cursor({ y1, cur_.x });
            break;
        case 'J':
            join(y1, y2 - y1 + 1, true);
            break;
        }
        return;
    }
    if (r.inclusive && b.x < len(b.y)) b.x = next_char(b.y, b.x);
    else if (r.inclusive && b.y + 1 < nlines()) b = { b.y + 1, 0 };
    std::string text = get_text(a, b);
    switch (op) {
    case 'y':
        yank(rg, text, false, false);
        set_cursor(a);
        break;
    case 'd':
        yank(rg, text, false, true);
        begin_change();
        delete_text(a, b);
        end_change();
        set_cursor(a);
        break;
    case 'c':
        yank(rg, text, false, true);
        begin_change();
        delete_text(a, b);
        mode_ = Mode::Insert;
        set_cursor(a);
        insert(1, 0);
        end_change();
        break;
    case '>': case '<':
        for (int i = 0; i < std::max(count, 1); i++) shift(a.y, b.y, op == '>' ? 1 : -1);
        set_cursor({ a.y, first_nonblank(a.y) });
        break;
    case '~': case 'u': case 'U':
        change_case(a, b, op);
        set_cursor(a);
        break;
    case 'J':
        join(a.y, b.y - a.y + 1, true);
        break;
    }
}

// Insert mode, until Esc. `how` is the command that started it (o and O
// repeat with a new line; 0 for a change's). With a count, what was typed
// goes in that many times.
void Editor::insert(int count, int how) {
    mode_ = Mode::Insert;
    begin_change();
    size_t first_key = cmd_keys_.size();
    // The line whose indent came by itself (it goes if nothing follows).
    int auto_indented = how == 'o' || how == 'O' ? cur_.y : -1;
    std::vector<std::string> replaced;  // R: what each typed character covered
    bool replace_mode = how == 'R';
    if (replace_mode) mode_ = Mode::Replace;
    auto put_text = [&](const std::string& s) {
        if (replace_mode && cur_.x < len(cur_.y)) {
            int end = next_char(cur_.y, cur_.x);
            replaced.push_back(line(cur_.y).substr(cur_.x, end - cur_.x));
            delete_text(cur_, { cur_.y, end });
        } else if (replace_mode) {
            replaced.push_back("");
        }
        set_cursor(insert_text(cur_, s));
    };
    auto newline = [&]() {
        std::string ind = autoindent_ ? indent_of(cur_.y) : "";
        // A line of nothing but indent loses it.
        if (autoindent_ && !ind.empty() && line(cur_.y).find_first_not_of(" \t") == std::string::npos) {
            set_line(cur_.y, "");
            cur_.x = 0;
        }
        set_cursor(insert_text(cur_, "\n" + ind));
        auto_indented = ind.empty() ? -1 : cur_.y;
    };
    auto drop_auto_indent = [&] {
        if (auto_indented == cur_.y && len(cur_.y) > 0 && cur_.x == len(cur_.y) &&
            line(cur_.y).find_first_not_of(" \t") == std::string::npos) {
            set_line(cur_.y, "");
            cur_.x = 0;
        }
    };
    auto handle = [&](int k) -> bool {
        switch (k) {
        case ESC: case ctrl('c'):
            return false;
        case '\r': case '\n':
            drop_auto_indent();
            newline();
            return true;
        case 127: case ctrl('h'):
            if (replace_mode) {
                if (cur_.x > 0) {
                    int px = prev_char(cur_.y, cur_.x);
                    std::string back = replaced.empty() ? "" : replaced.back();
                    if (!replaced.empty()) replaced.pop_back();
                    delete_text({ cur_.y, px }, cur_);
                    insert_text({ cur_.y, px }, back);
                    set_cursor({ cur_.y, px });
                }
            } else if (cur_.x > 0) {
                int px = prev_char(cur_.y, cur_.x);
                delete_text({ cur_.y, px }, cur_);
                set_cursor({ cur_.y, px });
            } else if (cur_.y > 0) {
                int x = len(cur_.y - 1);
                delete_text({ cur_.y - 1, x }, { cur_.y, 0 });
                set_cursor({ cur_.y - 1, x });
            }
            break;
        case K_DEL:
            if (cur_.x < len(cur_.y)) delete_text(cur_, { cur_.y, next_char(cur_.y, cur_.x) });
            else if (cur_.y + 1 < nlines()) delete_text(cur_, { cur_.y + 1, 0 });
            break;
        case ctrl('w'): {
            Pos a = cur_;
            if (a.x == 0) break;
            while (a.x > 0 && kind({ a.y, prev_char(a.y, a.x) }, false) == 0) a.x = prev_char(a.y, a.x);
            if (a.x > 0) {
                int k2 = kind({ a.y, prev_char(a.y, a.x) }, false);
                while (a.x > 0 && kind({ a.y, prev_char(a.y, a.x) }, false) == k2) a.x = prev_char(a.y, a.x);
            }
            delete_text(a, cur_);
            set_cursor(a);
            break;
        }
        case ctrl('u'): {
            int x = first_nonblank(cur_.y);
            if (x >= cur_.x) x = 0;
            delete_text({ cur_.y, x }, cur_);
            set_cursor({ cur_.y, x });
            break;
        }
        case ctrl('t'): case ctrl('d'): {
            int before = len(cur_.y);
            shift(cur_.y, cur_.y, k == ctrl('t') ? 1 : -1);
            set_cursor({ cur_.y, std::max(0, cur_.x + len(cur_.y) - before) });
            break;
        }
        case ctrl('v'): {
            int c = getkey();
            put_text(is_special(c) ? std::string() : utf8(c));
            break;
        }
        case ctrl('r'): {
            int r = getkey();
            if (auto rg = reg(r)) set_cursor(insert_text(cur_, rg->text + (rg->lines ? "\n" : "")));
            break;
        }
        case '\t':
            if (expandtab_) {
                int col = col_of(cur_.y, cur_.x);
                put_text(std::string(tabstop_ - col % tabstop_, ' '));
            } else {
                put_text("\t");
            }
            break;
        case K_LEFT: if (cur_.x > 0) set_cursor({ cur_.y, prev_char(cur_.y, cur_.x) }); break;
        case K_RIGHT: if (cur_.x < len(cur_.y)) set_cursor({ cur_.y, next_char(cur_.y, cur_.x) }); break;
        case K_UP: if (cur_.y > 0) set_cursor({ cur_.y - 1, x_at_col(cur_.y - 1, want_col_) }, true); break;
        case K_DOWN: if (cur_.y + 1 < nlines()) set_cursor({ cur_.y + 1, x_at_col(cur_.y + 1, want_col_) }, true); break;
        case K_HOME: set_cursor({ cur_.y, 0 }); break;
        case K_END: set_cursor({ cur_.y, len(cur_.y) }); break;
        case K_INS: replace_mode = !replace_mode; mode_ = replace_mode ? Mode::Replace : Mode::Insert; break;
        case K_PGUP: case K_PGDN: break;
        default:
            if (k >= 32 || k == ctrl('i')) put_text(utf8(k));
            break;
        }
        auto_indented = -1;
        return true;
    };
    for (;;) {
        draw();
        if (!handle(getkey())) break;
    }
    drop_auto_indent();
    // With a count, what was typed again (from the keys read, so ^V's and
    // ^R's go too).
    std::vector<int> typed(cmd_keys_.begin() + first_key, cmd_keys_.end());
    if (!typed.empty()) typed.pop_back();  // the Esc
    size_t keep = cmd_keys_.size();
    for (int i = 1; i < count; i++) {
        if (how == 'o' || how == 'O') newline();
        feed_.insert(feed_.begin(), typed.begin(), typed.end());
        feed_.insert(feed_.begin() + typed.size(), ESC);
        feed_only_++;
        while (handle(getkey())) {}
        feed_only_--;
        drop_auto_indent();
    }
    cmd_keys_.resize(keep);
    end_change();
    mode_ = Mode::Normal;
    marks_['^'] = cur_;
    if (cur_.x > 0) cur_.x = prev_char(cur_.y, cur_.x);
    set_cursor(cur_);
}

// ---- keys ------------------------------------------------------------------------

int Editor::getkey() {
    int k;
    if (!feed_.empty()) {
        k = feed_.front();
        feed_.pop_front();
    } else if (feed_only_) {
        k = ESC;
    } else {
        while ((k = term.key()) == -2) draw();
        if (k == -1) {
            // The input ended (a script): leave as :q! would.
            quit_ = true;
            throw Fail {};
        }
        if (recording_ && k >= 0) macro_.push_back(k);
    }
    if (k >= 0) cmd_keys_.push_back(k);
    return k;
}

void Editor::normal() {
    cmd_keys_.clear();
    is_change_ = false;
    int count = 0, rg = 0;
    int k;
    for (;;) {
        k = getkey();
        if (k == -2) return;
        if (k == '"') {
            rg = getkey();
            if (!(isalnum(rg) || rg == '"' || rg == '_' || rg == '-')) throw Fail {};
            continue;
        }
        if ((k >= '1' && k <= '9') || (k == '0' && count > 0)) {
            count = std::min(count * 10 + (k - '0'), 1000000);
            cmd_keys_.pop_back();
            continue;
        }
        break;
    }
    int n = std::max(count, 1);
    msg_.clear();
    auto change = [&] { is_change_ = true; };
    auto finish = [&] {
        if (is_change_ && feed_only_ == 0) {
            dot_keys_ = cmd_keys_;
            dot_count_ = count;
        }
    };
    switch (k) {
    case ESC: case ctrl('c'):
        break;
    case ':': {
        auto cmd = prompt(':');
        if (cmd) ex(*cmd);
        break;
    }
    case 'i': case 'a': case 'I': case 'A': case 'o': case 'O': case 'R': {
        change();
        begin_change();
        if (k == 'a' && len(cur_.y) > 0) cur_.x = next_char(cur_.y, cur_.x);
        if (k == 'I') cur_.x = line(cur_.y).find_first_not_of(" \t") == std::string::npos ? len(cur_.y) : first_nonblank(cur_.y);
        if (k == 'A') cur_.x = len(cur_.y);
        if (k == 'o' || k == 'O') {
            std::string ind = autoindent_ ? indent_of(cur_.y) : "";
            int y = k == 'o' ? cur_.y + 1 : cur_.y;
            replace(y, 0, { ind });
            cur_ = { y, (int)ind.size() };
        }
        insert(n, k);
        end_change();
        break;
    }
    case 'x': case K_DEL: case 'X': case 's': {
        change();
        if (len(cur_.y) == 0) {
            if (k == 's') {
                begin_change();
                insert(1, 0);
                end_change();
            }
            break;
        }
        Range r { cur_, cur_ };
        if (k == 'X') {
            if (cur_.x == 0) break;
            for (int i = 0; i < n && r.a.x > 0; i++) r.a.x = prev_char(r.a.y, r.a.x);
        } else {
            for (int i = 0; i < n && r.b.x < len(r.b.y); i++) r.b.x = next_char(r.b.y, r.b.x);
        }
        apply_op(k == 's' ? 'c' : 'd', r, rg, 1);
        break;
    }
    case 'S': case 'C': case 'D': case 'Y': {
        if (k == 'Y') {
            apply_op('y', { cur_, { std::min(cur_.y + n - 1, nlines() - 1), 0 }, true }, rg, 1);
            break;
        }
        change();
        if (k == 'S') {
            apply_op('c', { cur_, { std::min(cur_.y + n - 1, nlines() - 1), 0 }, true }, rg, 1);
            break;
        }
        Pos end { std::min(cur_.y + n - 1, nlines() - 1), 0 };
        end.x = len(end.y);
        apply_op(k == 'C' ? 'c' : 'd', { cur_, end }, rg, 1);
        if (k == 'D') set_cursor(cur_);
        break;
    }
    case 'd': case 'c': case 'y': case '<': case '>': {
        int op = k;
        int m = getkey();
        int mcount = 0;
        while ((m >= '1' && m <= '9') || (m == '0' && mcount > 0)) {
            mcount = mcount * 10 + (m - '0');
            m = getkey();
        }
        int total = (count ? count : 1) * (mcount ? mcount : 1);
        int given = count || mcount ? total : 0;
        if (op != 'y') change();
        if (m == op) {
            int y2 = std::min(cur_.y + total - 1, nlines() - 1);
            apply_op(op, { cur_, { y2, 0 }, true }, rg, 1);
            break;
        }
        auto r = motion(m, given, op);
        if (!r) throw Fail {};
        apply_op(op, *r, rg, 1);
        break;
    }
    case 'g': {
        int g = getkey();
        if (g == '~' || g == 'u' || g == 'U') {
            change();
            int m = getkey();
            int op = g;
            if (m == g || (m == 'u' && g == 'u') || (m == 'U' && g == 'U') || (g == '~' && m == '~')) {
                int y2 = std::min(cur_.y + n - 1, nlines() - 1);
                apply_op(op, { cur_, { y2, 0 }, true }, rg, 1);
            } else {
                auto r = motion(m, count, op);
                if (!r) throw Fail {};
                apply_op(op, *r, rg, 1);
            }
        } else if (g == 'J') {
            change();
            join(cur_.y, n, false);
        } else if (g == 'v') {
            if (!last_visual_) throw Fail {};
            visual_start_ = last_visual_->first;
            set_cursor(last_visual_->second);
            visual(last_visual_lines_ ? 'V' : 'v');
        } else if (g == 'i') {
            change();
            if (marks_.count('^')) set_cursor(marks_['^']);
            mode_ = Mode::Insert;
            cur_ = marks_.count('^') ? marks_['^'] : cur_;
            clamp();
            begin_change();
            insert(n, 'i');
            end_change();
        } else {
            feed_.push_front(g);
            cmd_keys_.pop_back();
            auto r = motion('g', count, 0);
            if (!r) throw Fail {};
            set_cursor(r->b, false);
        }
        break;
    }
    case 'p': case 'P':
        change();
        put(rg, k == 'p', n);
        break;
    case 'r': {
        int c = getkey();
        if (c == ESC || len(cur_.y) == 0) break;
        change();
        Pos b = cur_;
        for (int i = 0; i < n; i++) {
            if (b.x >= len(b.y)) throw Fail {};
            b.x = next_char(b.y, b.x);
        }
        begin_change();
        delete_text(cur_, b);
        if (is_enter(c)) {
            Pos e = insert_text(cur_, "\n");
            set_cursor(e);
        } else {
            std::string s;
            for (int i = 0; i < n; i++) s += utf8(c);
            Pos e = insert_text(cur_, s);
            set_cursor({ e.y, prev_char(e.y, e.x) });
        }
        end_change();
        break;
    }
    case '~': {
        if (len(cur_.y) == 0) break;
        change();
        Pos b = cur_;
        for (int i = 0; i < n && b.x < len(b.y); i++) b.x = next_char(b.y, b.x);
        change_case(cur_, b, '~');
        set_cursor({ b.y, std::min(b.x, last_char(b.y)) });
        break;
    }
    case 'J':
        change();
        join(cur_.y, n, true);
        break;
    case 'u': undo(); break;
    case ctrl('r'): redo(); break;
    case 'U': undo(); break;
    case '.': {
        if (dot_keys_.empty()) break;
        std::vector<int> keys;
        int c = count ? count : dot_count_;
        if (c) for (char d : std::to_string(c)) keys.push_back(d);
        keys.insert(keys.end(), dot_keys_.begin(), dot_keys_.end());
        feed_.insert(feed_.begin(), keys.begin(), keys.end());
        feed_only_++;
        try {
            normal();
        } catch (...) {
            feed_only_--;
            throw;
        }
        feed_only_--;
        dot_count_ = c;
        return;
    }
    case ctrl('a'): change(); add_number(n); break;
    case ctrl('x'): change(); add_number(-n); break;
    case '&':
        if (!have_sub_) throw Fail {};
        change();
        substitute(cur_.y, cur_.y, "/" + last_sub_pat_ + "/" + last_sub_rep_ + "/");
        break;
    case 'v': case 'V':
        visual_start_ = cur_;
        visual(k);
        break;
    case 'm': {
        int m = getkey();
        if (!(islower(m) || m == '\'' || m == '`')) throw Fail {};
        marks_[m == '`' ? '\'' : m] = cur_;
        break;
    }
    case 'q':
        if (recording_) {
            if (!macro_.empty()) macro_.pop_back();  // this q
            std::string text;
            for (int key : macro_) if (!is_special(key)) text += utf8(key);
            yank(recording_, text, false, false);
            regs_['"'] = regs_[recording_];
            recording_ = 0;
        } else {
            int r = getkey();
            if (!(isalnum(r) || r == '"')) throw Fail {};
            recording_ = isupper(r) ? tolower(r) : r;
            macro_.clear();
        }
        break;
    case '@': {
        int r = getkey();
        if (r == '@') r = last_macro_;
        if (r == ':') {
            if (!history_[':'].empty()) for (int i = 0; i < n; i++) ex(history_[':'].back());
            break;
        }
        auto rg2 = reg(r);
        if (!rg2) throw Fail {};
        last_macro_ = r;
        std::vector<int> keys;
        for (int i = 0; i < n; i++) {
            auto ks = keys_of(rg2->text);
            keys.insert(keys.end(), ks.begin(), ks.end());
        }
        feed_.insert(feed_.begin(), keys.begin(), keys.end());
        break;
    }
    case 'Z': {
        int z = getkey();
        if (z == 'Z') ex("x");
        else if (z == 'Q') ex("q!");
        break;
    }
    case ctrl('g'): file_info(); break;
    case ctrl('l'): full_redraw_ = true; break;
    case ctrl('e'): top_ = std::min(top_ + n, nlines() - 1); if (cur_.y < top_) set_cursor({ top_, cur_.x }); break;
    case ctrl('y'): top_ = std::max(top_ - n, 0); if (cur_.y >= top_ + text_rows()) set_cursor({ top_ + text_rows() - 1, cur_.x }); break;
    case ctrl('d'): case ctrl('u'): {
        int half = std::max(text_rows() / 2, 1) * n;
        int d = k == ctrl('d') ? half : -half;
        top_ = std::clamp(top_ + d, 0, std::max(nlines() - 1, 0));
        set_cursor({ std::clamp(cur_.y + d, 0, nlines() - 1), 0 });
        cur_.x = first_nonblank(cur_.y);
        break;
    }
    case ctrl('f'): case ctrl('b'): case K_PGDN: case K_PGUP: {
        int page = std::max(text_rows() - 2, 1) * n;
        int d = k == ctrl('f') || k == K_PGDN ? page : -page;
        top_ = std::clamp(top_ + d, 0, std::max(nlines() - 1, 0));
        set_cursor({ std::clamp(d > 0 ? top_ : top_ + text_rows() - 1, 0, nlines() - 1), 0 });
        cur_.x = first_nonblank(cur_.y);
        break;
    }
    case 'z': {
        int z = getkey();
        int y = count ? std::min(count - 1, nlines() - 1) : cur_.y;
        set_cursor({ y, cur_.x }, true);
        if (z == 't' || is_enter(z)) top_ = y;
        else if (z == 'z' || z == '.') top_ = std::max(y - text_rows() / 2, 0);
        else if (z == 'b' || z == '-') top_ = std::max(y - text_rows() + 1, 0);
        if (is_enter(z) || z == '.' || z == '-') cur_.x = first_nonblank(y);
        break;
    }
    default: {
        auto r = motion(k, count, 0);
        if (!r) throw Fail {};
        bool vertical = r->lines && (k == 'j' || k == 'k' || k == K_UP || k == K_DOWN || k == ctrl('n') || k == ctrl('p') || k == ctrl('j') || k == K_PGDN || k == K_PGUP);
        if (vertical) {
            Pos p = r->b;
            p.x = want_col_ == INT_MAX ? last_char(p.y) : x_at_col(p.y, want_col_);
            set_cursor(p, true);
        } else {
            bool keep = k == '$' || k == K_END;
            set_cursor(r->b, keep);
        }
        break;
    }
    }
    finish();
}

// Visual mode, v or V: moves change the selection; an operator ends it.
void Editor::visual(int how) {
    mode_ = how == 'V' ? Mode::VisualLine : Mode::Visual;
    for (;;) {
        draw();
        int count = 0, rg = 0;
        int k = getkey();
        if (k == -2) continue;
        if (k == '"') {
            rg = getkey();
            k = getkey();
        }
        while ((k >= '1' && k <= '9') || (k == '0' && count > 0)) {
            count = count * 10 + (k - '0');
            k = getkey();
        }
        auto [a, b] = selection();
        bool lines = mode_ == Mode::VisualLine;
        auto leave = [&] {
            last_visual_ = { visual_start_, cur_ };
            last_visual_lines_ = lines;
            marks_['<'] = a;
            marks_['>'] = b;
            mode_ = Mode::Normal;
        };
        Range r { a, b, lines, true };
        switch (k) {
        case ESC: case ctrl('c'):
            leave();
            set_cursor(cur_);
            return;
        case 'v': case 'V':
            if ((k == 'V') == lines) {
                leave();
                set_cursor(cur_);
                return;
            }
            mode_ = k == 'V' ? Mode::VisualLine : Mode::Visual;
            continue;
        case 'o': std::swap(visual_start_, cur_); continue;
        case 'd': case 'x': case K_DEL: case 'X': case 'D': case 'y': case 'Y': case 'c': case 's': case 'C': case 'S': case 'R':
        case '<': case '>': case '~': case 'u': case 'U': case 'J': {
            leave();
            int op = k == 'x' || k == K_DEL ? 'd' : k == 's' ? 'c' : k;
            if (k == 'X' || k == 'D' || k == 'Y' || k == 'C' || k == 'S' || k == 'R') {
                r.lines = true;
                op = k == 'X' || k == 'D' ? 'd' : k == 'Y' ? 'y' : 'c';
            }
            if (op != 'y') is_change_ = true;
            if (op == 'J') {
                join(a.y, b.y - a.y + 1, true);
                return;
            }
            apply_op(op, r, rg, count);
            return;
        }
        case 'r': {
            int c = getkey();
            leave();
            if (c == ESC) return;
            is_change_ = true;
            begin_change();
            for (int y = a.y; y <= b.y; y++) {
                int from = lines || y > a.y ? 0 : a.x;
                int to = lines || y < b.y ? len(y) : std::min(next_char(y, b.x), len(y));
                std::string s = line(y).substr(0, from);
                for (int x = from; x < to; x = next_char(y, x)) s += utf8(c);
                set_line(y, s + line(y).substr(to));
            }
            end_change();
            set_cursor(a);
            return;
        }
        case 'p': case 'P': {
            leave();
            is_change_ = true;
            auto saved = reg(rg);
            if (!saved) return;
            int before = nlines();
            begin_change();
            apply_op('d', r, '_', 1);
            // In place of the selection: lines as lines, text as text.
            regs_['\x01'] = { saved->text, saved->lines || lines };
            if (lines) {
                bool at_end = b.y >= before - 1 && a.y > 0;
                if (before == b.y - a.y + 1) {
                    put('\x01', false, 1);
                    replace(nlines() - 1, 1, {});
                } else {
                    set_cursor({ at_end ? nlines() - 1 : a.y, 0 });
                    put('\x01', at_end, 1);
                }
            } else {
                bool at_end = a.x >= len(a.y) && len(a.y) > 0;
                set_cursor(at_end ? Pos { a.y, last_char(a.y) } : a);
                if (saved->lines) {
                    // Lines into text: the line splits round them.
                    Pos e = insert_text(cur_, "\n");
                    set_cursor({ e.y - 1, 0 });
                    put('\x01', true, 1);
                } else {
                    put('\x01', at_end, 1);
                }
            }
            regs_.erase('\x01');
            end_change();
            return;
        }
        case ':': {
            leave();
            auto cmd = prompt(':');
            if (cmd) {
                std::string c = *cmd;
                if (c.rfind("'<,'>", 0) != 0) c = "'<,'>" + c;
                ex(c);
            }
            return;
        }
        case 'i': case 'a': {
            auto tr = text_object(k, std::max(count, 1));
            if (!tr) continue;
            Pos ta = tr->a, tb = tr->b;
            if (!tr->inclusive && !tr->lines && tb.x > 0) tb.x = prev_char(tb.y, tb.x);
            else if (!tr->inclusive && !tr->lines && tb.x == 0 && tb.y > ta.y) tb = { tb.y - 1, last_char(tb.y - 1) };
            visual_start_ = ta;
            cur_ = tb;
            if (tr->lines) mode_ = Mode::VisualLine;
            continue;
        }
        default: {
            if (k == 'g') {
                int g = getkey();
                feed_.push_front(g);
            }
            auto mr = motion(k, count, 0);
            if (!mr) continue;
            bool vertical = mr->lines && (k == 'j' || k == 'k' || k == K_UP || k == K_DOWN);
            if (vertical) {
                Pos p = mr->b;
                p.x = want_col_ == INT_MAX ? last_char(p.y) : x_at_col(p.y, want_col_);
                cur_ = p;
                clamp();
            } else {
                set_cursor(mr->b, k == '$');
            }
        }
        }
    }
}

// The selection, in order; b is its last character.
std::pair<Pos, Pos> Editor::selection() const {
    Pos a = visual_start_, b = cur_;
    if (b < a) std::swap(a, b);
    a.y = std::clamp(a.y, 0, nlines() - 1);
    b.y = std::clamp(b.y, 0, nlines() - 1);
    return { a, b };
}

// ---- the command line ------------------------------------------------------------

// Whether `name` is `full` cut to at least `min` letters (:w for :write).
bool is_prefix(const std::string& name, const char* full, size_t min) {
    return name.size() >= min && name.size() <= strlen(full) && strncmp(full, name.c_str(), name.size()) == 0;
}

// Reads a line on the status line after `kind` (: / ?). nullopt if it's
// abandoned (Esc, or Backspace with nothing typed).
std::optional<std::string> Editor::prompt(char kind) {
    std::string s;
    auto& hist = history_[kind == '?' ? '/' : kind];
    int h = (int)hist.size();
    for (;;) {
        std::string shown = std::string(1, kind) + s;
        draw(shown, (int)keys_of(shown).size());
        int k = getkey();
        if (k == -2) continue;
        if (is_enter(k)) break;
        if (k == ESC || k == ctrl('c')) return std::nullopt;
        if (is_backspace(k)) {
            if (s.empty()) return std::nullopt;
            int x = (int)s.size() - 1;
            while (x > 0 && is_cont(s[x])) x--;
            s.erase(x);
        } else if (k == ctrl('u')) {
            s.clear();
        } else if (k == ctrl('w')) {
            while (!s.empty() && s.back() == ' ') s.pop_back();
            while (!s.empty() && s.back() != ' ' && s.back() != '/') s.pop_back();
        } else if (k == ctrl('v')) {
            int c = getkey();
            if (!is_special(c)) s += utf8(c);
        } else if (k == ctrl('r')) {
            if (auto r = reg(getkey())) s += r->text;
        } else if (k == K_UP || k == K_DOWN) {
            h = std::clamp(h + (k == K_UP ? -1 : 1), 0, (int)hist.size());
            s = h < (int)hist.size() ? hist[h] : "";
        } else if (!is_special(k) && (k >= 32 || k == '\t')) {
            s += utf8(k);
        }
    }
    if (!s.empty() && (hist.empty() || hist.back() != s)) hist.push_back(s);
    return s;
}

// A line address: N . $ 'x /pat/ ?pat?, then +N -N. Lines from 0;
// nullopt if there's none.
std::optional<int> Editor::address(std::string_view& s) {
    auto skip = [&] { while (!s.empty() && s[0] == ' ') s.remove_prefix(1); };
    skip();
    std::optional<int> y;
    if (s.empty()) return y;
    if (isdigit((unsigned char)s[0])) {
        int v = 0;
        while (!s.empty() && isdigit((unsigned char)s[0])) {
            v = v * 10 + (s[0] - '0');
            s.remove_prefix(1);
        }
        y = v - 1;
    } else if (s[0] == '.') {
        y = cur_.y;
        s.remove_prefix(1);
    } else if (s[0] == '$') {
        y = nlines() - 1;
        s.remove_prefix(1);
    } else if (s[0] == '\'' && s.size() > 1) {
        auto it = marks_.find(s[1]);
        if (it == marks_.end()) {
            message("Mark not set", true);
            throw Fail {};
        }
        y = it->second.y;
        s.remove_prefix(2);
    } else if (s[0] == '/' || s[0] == '?') {
        char d = s[0];
        size_t e = 1;
        std::string pat;
        while (e < s.size() && s[e] != d) {
            if (s[e] == '\\' && e + 1 < s.size() && s[e + 1] == d) e++;
            pat += s[e++];
        }
        s.remove_prefix(std::min(e + 1, s.size()));
        if (!pat.empty()) last_search_ = pat;
        Pos from = d == '/' ? Pos { cur_.y, len(cur_.y) } : Pos { cur_.y, 0 };
        auto p = search(last_search_, d == '/', from, true);
        if (!p) throw Fail {};
        y = p->y;
    }
    for (;;) {
        skip();
        if (s.empty() || (s[0] != '+' && s[0] != '-')) break;
        int sign = s[0] == '+' ? 1 : -1;
        s.remove_prefix(1);
        int v = 0;
        bool digits = false;
        while (!s.empty() && isdigit((unsigned char)s[0])) {
            v = v * 10 + (s[0] - '0');
            s.remove_prefix(1);
            digits = true;
        }
        y = y.value_or(cur_.y) + sign * (digits ? v : 1);
    }
    return y;
}

void Editor::ex(std::string cmd) {
    try {
        ex_one(cmd, false);
    } catch (Fail&) {
        if (msg_.empty()) message("Invalid command", true);
    }
}

void Editor::ex_one(std::string_view s, bool in_global) {
    while (!s.empty() && (s[0] == ' ' || s[0] == ':')) s.remove_prefix(1);
    std::optional<int> y1, y2;
    if (!s.empty() && s[0] == '%') {
        y1 = 0;
        y2 = nlines() - 1;
        s.remove_prefix(1);
    } else {
        y1 = address(s);
        while (!s.empty() && (s[0] == ',' || s[0] == ';')) {
            if (s[0] == ';' && y1) set_cursor({ *y1, 0 });
            s.remove_prefix(1);
            auto a = address(s);
            if (y2) y1 = y2;
            y2 = a ? a : y1;
            if (!y1) y1 = cur_.y;
        }
    }
    bool ranged = y1.has_value();
    int a = y1.value_or(cur_.y), b = y2.value_or(a);
    if (b < a) std::swap(a, b);
    while (!s.empty() && s[0] == ' ') s.remove_prefix(1);
    // The command's name: letters, or one character.
    size_t n = 0;
    while (n < s.size() && isalpha((unsigned char)s[n])) n++;
    if (n == 0 && !s.empty()) n = 1;
    std::string name(s.substr(0, n));
    s.remove_prefix(n);
    bool bang = !s.empty() && s[0] == '!';
    if (bang) s.remove_prefix(1);
    std::string arg(s);
    while (!arg.empty() && arg[0] == ' ') arg.erase(0, 1);
    while (!arg.empty() && arg.back() == ' ') arg.pop_back();
    bool zero_ok = is_prefix(name, "read", 1) || is_prefix(name, "put", 2);
    if (ranged && (a < (zero_ok ? -1 : 0) || b >= nlines())) {
        if (name.empty()) {
            a = std::clamp(a, 0, nlines() - 1);
            b = a;
        } else {
            message("Invalid range", true);
            throw Fail {};
        }
    }
    auto is = [&](const char* full, size_t min) { return is_prefix(name, full, min); };
    auto reg_arg = [&]() -> int { return arg.empty() ? 0 : (unsigned char)arg[0]; };
    if (name.empty()) {
        if (ranged) {
            jump_mark();
            set_cursor({ b, first_nonblank(b) });
        }
    } else if (is("write", 1) || is("wq", 2) || is("xit", 1) || is("exit", 3)) {
        bool quit = name == "wq" || name[0] == 'x' || name[0] == 'e';
        std::string target = arg.empty() ? file_ : arg;
        if (target.empty()) {
            message("No file name", true);
            throw Fail {};
        }
        bool whole = !ranged;
        if (name[0] == 'x' || name[0] == 'e') {
            if (!dirty() && arg.empty()) {
                quit_ = true;
                return;
            }
        }
        if (!arg.empty() && !bang && target != file_ && access(target.c_str(), F_OK) == 0 && whole) {
            message("File exists (add ! to override)", true);
            throw Fail {};
        }
        if (!write_file(target, whole ? 0 : a, whole ? nlines() - 1 : b)) throw Fail {};
        if (file_.empty()) file_ = target;
        if (whole && target == file_) saved_id_ = undo_.empty() ? 0 : undo_.back().id;
        if (quit) quit_ = true;
    } else if (is("quit", 1)) {
        if (dirty() && !bang) {
            message("No write since last change (add ! to override)", true);
            throw Fail {};
        }
        quit_ = true;
    } else if (is("edit", 1)) {
        if (dirty() && !bang) {
            message("No write since last change (add ! to override)", true);
            throw Fail {};
        }
        std::string target = arg.empty() ? file_ : arg;
        if (target.empty()) throw Fail {};
        lines_ = { "" };
        no_lines_ = false;
        undo_.clear();
        redo_.clear();
        marks_.clear();
        saved_id_ = 0;
        file_ = target;
        long bytes = 0;
        bool ok = read_file(target, 0, &bytes);
        if (ok && nlines() > 1) lines_.erase(lines_.begin() + nlines() - 1);
        set_cursor({ 0, 0 });
        top_ = 0;
        if (ok) message("\"" + target + "\" " + std::to_string(nlines()) + "L, " + std::to_string(bytes) + "B");
        else message("\"" + target + "\" [New File]");
    } else if (is("read", 1)) {
        if (arg.empty()) throw Fail {};
        int at = (ranged ? b : cur_.y) + 1;
        long bytes = 0;
        begin_change();
        bool ok = read_file(arg, at, &bytes);
        end_change();
        if (!ok) {
            if (msg_.empty()) message("Can't open \"" + arg + "\"", true);
            throw Fail {};
        }
        int y = std::min(at, nlines() - 1);
        set_cursor({ y, first_nonblank(y) });
    } else if (is("file", 1)) {
        if (!arg.empty()) file_ = arg;
        file_info();
    } else if (is("delete", 1)) {
        apply_op('d', { { a, 0 }, { b, 0 }, true }, reg_arg(), 1);
    } else if (is("yank", 1)) {
        Pos keep = cur_;
        apply_op('y', { { a, 0 }, { b, 0 }, true }, reg_arg(), 1);
        set_cursor(keep);
    } else if (is("put", 2)) {
        set_cursor({ b, cur_.x });
        auto r = reg(reg_arg());
        if (!r) throw Fail {};
        regs_['\x01'] = { r->text, true };
        put('\x01', !bang, 1);
        regs_.erase('\x01');
    } else if (is("join", 1)) {
        join(a, ranged && b > a ? b - a + 1 : 2, !bang);
    } else if (name == ">" || name == "<") {
        int times = 1 + (int)std::count(arg.begin(), arg.end(), name[0]);
        for (int i = 0; i < times; i++) shift(a, b, name == ">" ? 1 : -1);
        set_cursor({ b, first_nonblank(b) });
    } else if (is("move", 1) || is("t", 1) || is("copy", 2)) {
        std::string_view d = arg;
        std::optional<int> to;
        if (!d.empty() && d[0] == '0') {
            to = -1;
        } else {
            to = address(d);
        }
        if (!to) throw Fail {};
        std::vector<std::string> chunk(lines_.begin() + a, lines_.begin() + b + 1);
        begin_change();
        int dest = *to;
        if (name[0] == 'm') {
            if (dest >= a && dest < b) {
                end_change();
                message("Move lines into themselves", true);
                throw Fail {};
            }
            replace(a, b - a + 1, {});
            if (dest >= b) dest -= b - a + 1;
        }
        replace(dest + 1, 0, chunk);
        end_change();
        set_cursor({ dest + (int)chunk.size(), 0 });
        cur_.x = first_nonblank(cur_.y);
    } else if (is("k", 1) || is("mark", 2) || (name.size() == 2 && name[0] == 'k')) {
        if (name.size() == 2 && name[0] == 'k') arg = name.substr(1);
        if (arg.empty()) throw Fail {};
        marks_[(unsigned char)arg[0]] = { b, 0 };
    } else if (is("substitute", 1) || name == "&") {
        if (name == "&") {
            if (!have_sub_) throw Fail {};
            substitute(a, b, "/" + last_sub_pat_ + "/" + last_sub_rep_ + "/" + arg);
        } else {
            substitute(a, b, arg);
        }
    } else if (is("global", 1) || is("vglobal", 1)) {
        if (in_global) throw Fail {};
        if (!ranged) {
            a = 0;
            b = nlines() - 1;
        }
        global(a, b, arg, name[0] == 'v' || bang);
    } else if (is("normal", 4)) {
        auto keys = keys_of(arg);
        for (int y = a; y <= b; y++) {
            if (ranged) set_cursor({ y, 0 });
            feed_.insert(feed_.end(), keys.begin(), keys.end());
            feed_only_++;
            Mode saved = mode_;
            try {
                while (!feed_.empty()) normal();
            } catch (Fail&) {
                feed_.clear();
            }
            feed_only_--;
            mode_ = saved;
            if (!ranged) break;
        }
    } else if (is("set", 2)) {
        if (arg.empty()) {
            message(std::string(number_ ? "number" : "nonumber") + (autoindent_ ? " autoindent" : " noautoindent") +
                (ignorecase_ ? " ignorecase" : " noignorecase") + (expandtab_ ? " expandtab" : " noexpandtab") +
                (list_ ? " list" : " nolist") + (wrapscan_ ? " wrapscan" : " nowrapscan") +
                " tabstop=" + std::to_string(tabstop_) + " shiftwidth=" + std::to_string(shiftwidth_));
        } else {
            size_t i = 0;
            while (i < arg.size()) {
                size_t e = arg.find(' ', i);
                if (e == std::string::npos) e = arg.size();
                set_option(std::string_view(arg).substr(i, e - i));
                i = e + 1;
            }
        }
        full_redraw_ = true;
    } else if (is("nohlsearch", 3)) {
        // There's no highlighting to turn off.
    } else if (is("help", 1)) {
        message("vi: see the top of userspace/cmd/vi.cpp; :q to quit, :wq to save and quit, i to type, Esc to stop");
    } else if (is("undo", 1)) {
        undo();
    } else if (is("redo", 3)) {
        redo();
    } else if (is("print", 1) || is("p", 1)) {
        set_cursor({ b, first_nonblank(b) });
    } else {
        message("Not an editor command: " + name, true);
        throw Fail {};
    }
}

void Editor::set_option(std::string_view o) {
    if (o.empty()) return;
    bool query = o.back() == '?';
    if (query) o.remove_suffix(1);
    bool on = true;
    std::string_view name = o;
    std::optional<int> value;
    if (size_t eq = o.find('='); eq != std::string_view::npos) {
        name = o.substr(0, eq);
        value = atoi(std::string(o.substr(eq + 1)).c_str());
    } else if (o.substr(0, 2) == "no") {
        on = false;
        name = o.substr(2);
    }
    struct Bool { const char *full, *abbrev; bool* v; };
    Bool bools[] = { { "number", "nu", &number_ }, { "autoindent", "ai", &autoindent_ }, { "ignorecase", "ic", &ignorecase_ },
        { "expandtab", "et", &expandtab_ }, { "list", "list", &list_ }, { "wrapscan", "ws", &wrapscan_ } };
    for (auto& bo : bools) {
        if (name == bo.full || name == bo.abbrev) {
            if (query) message(std::string(*bo.v ? "" : "no") + bo.full);
            else *bo.v = on;
            return;
        }
    }
    struct Num { const char *full, *abbrev; int* v; };
    Num nums[] = { { "tabstop", "ts", &tabstop_ }, { "shiftwidth", "sw", &shiftwidth_ } };
    for (auto& nu : nums) {
        if (name == nu.full || name == nu.abbrev) {
            if (query || !value) message(std::string(nu.full) + "=" + std::to_string(*nu.v));
            else if (*value < 1 || *value > 32) message("Invalid value", true);
            else *nu.v = *value;
            return;
        }
    }
    message("Unknown option: " + std::string(name), true);
}

// :s/pat/rep/flags on lines y1..y2.
void Editor::substitute(int y1, int y2, std::string_view args) {
    std::string pat, rep, flags;
    if (args.empty() || isalnum((unsigned char)args[0]) || args[0] == ' ') {
        // :s with no pattern: again, with these flags.
        if (!have_sub_) throw Fail {};
        pat = last_sub_pat_;
        rep = last_sub_rep_;
        flags = std::string(args);
    } else {
        char d = args[0];
        size_t i = 1;
        auto part = [&](std::string& out) {
            while (i < args.size() && args[i] != d) {
                if (args[i] == '\\' && i + 1 < args.size()) {
                    if (args[i + 1] == d) {
                        out += d;
                        i += 2;
                        continue;
                    }
                    out += args[i++];
                }
                out += args[i++];
            }
            if (i < args.size()) i++;
        };
        part(pat);
        part(rep);
        flags = std::string(args.substr(std::min(i, args.size())));
        if (pat.empty()) pat = last_search_;
        last_sub_pat_ = pat;
        last_sub_rep_ = rep;
        have_sub_ = true;
    }
    if (pat.empty()) {
        message("No previous pattern", true);
        throw Fail {};
    }
    last_search_ = pat;
    bool global = flags.find('g') != std::string::npos;
    bool icase = flags.find('i') != std::string::npos || (ignorecase_ && flags.find('I') == std::string::npos);
    Regex re(pat, icase);
    if (!re.ok) {
        message("Bad pattern: " + re.error, true);
        throw Fail {};
    }
    int count = 0, last_y = -1;
    begin_change();
    for (int y = y1; y <= y2 && y < nlines(); y++) {
        const std::string s = line(y);
        std::string out;
        int x = 0;
        bool changed = false;
        regmatch_t g[10];
        while (x <= (int)s.size()) {
            auto m = re.find(s, x, g, 10);
            if (!m) break;
            out += s.substr(x, m->first - x);
            for (size_t i = 0; i < rep.size(); i++) {
                char c = rep[i];
                if (c == '&') {
                    out += s.substr(m->first, m->second - m->first);
                } else if (c == '\\' && i + 1 < rep.size()) {
                    char e = rep[++i];
                    if (e >= '0' && e <= '9') {
                        int gi = e - '0';
                        if (g[gi].rm_so >= 0) out += s.substr(g[gi].rm_so, g[gi].rm_eo - g[gi].rm_so);
                    } else if (e == 'n' || e == 'r') {
                        out += '\n';
                    } else if (e == 't') {
                        out += '\t';
                    } else {
                        out += e;
                    }
                } else {
                    out += c;
                }
            }
            changed = true;
            count++;
            if (m->second == m->first) {
                if (m->first < (int)s.size()) {
                    int nx = next_char(y, m->first);
                    out += s.substr(m->first, nx - m->first);
                    x = nx;
                } else {
                    x = (int)s.size() + 1;
                }
            } else {
                x = m->second;
            }
            if (!global) break;
        }
        if (!changed) continue;
        if (x <= (int)s.size()) out += s.substr(x);
        std::vector<std::string> parts;
        size_t st = 0;
        for (;;) {
            size_t e = out.find('\n', st);
            parts.push_back(out.substr(st, e == std::string::npos ? e : e - st));
            if (e == std::string::npos) break;
            st = e + 1;
        }
        int added = (int)parts.size() - 1;
        replace(y, 1, parts);
        y += added;
        y2 += added;
        last_y = y;
    }
    end_change();
    if (count == 0) {
        message("Pattern not found: " + pat, true);
        throw Fail {};
    }
    set_cursor({ last_y, first_nonblank(last_y) });
    if (count > 1) message(std::to_string(count) + " substitutions");
}

// :g/pat/cmd (or :v, for the lines that don't match).
void Editor::global(int y1, int y2, std::string_view args, bool invert) {
    if (args.empty()) throw Fail {};
    char d = args[0];
    size_t i = 1;
    std::string pat;
    while (i < args.size() && args[i] != d) {
        if (args[i] == '\\' && i + 1 < args.size() && args[i + 1] == d) i++;
        pat += args[i++];
    }
    std::string cmd(args.substr(std::min(i + 1, args.size())));
    if (pat.empty()) pat = last_search_;
    last_search_ = pat;
    Regex re(pat, ignorecase_);
    if (!re.ok) {
        message("Bad pattern: " + re.error, true);
        throw Fail {};
    }
    gmarks_.assign(nlines(), 0);
    int marked = 0;
    for (int y = y1; y <= y2; y++) {
        bool m = re.find(line(y), 0).has_value();
        if (m != invert) {
            gmarks_[y] = 1;
            marked++;
        }
    }
    if (marked == 0) {
        gmarks_.clear();
        message("Pattern not found: " + pat, true);
        throw Fail {};
    }
    if (cmd.empty()) cmd = "p";
    begin_change();
    try {
        for (int y = 0; y < (int)gmarks_.size();) {
            if (!gmarks_[y]) {
                y++;
                continue;
            }
            gmarks_[y] = 0;
            set_cursor({ y, 0 });
            try {
                ex_one(cmd, true);
            } catch (Fail&) {
                msg_.clear();
            }
            // :m can move a marked line above this one.
            if (cmd[0] == 'm') y = 0;
        }
    } catch (...) {
        gmarks_.clear();
        end_change();
        throw;
    }
    gmarks_.clear();
    end_change();
}

// ---- files -------------------------------------------------------------------------

// Reads a file into new lines before line `at` (whose text it ends with).
bool Editor::read_file(const std::string& name, int at, long* bytes) {
    int fd = ::open(name.c_str(), O_RDONLY);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
        close(fd);
        message("\"" + name + "\" is a directory", true);
        return false;
    }
    std::string data;
    char buf[8192];
    for (;;) {
        ssize_t n = ::read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        data.append(buf, n);
    }
    close(fd);
    *bytes = (long)data.size();
    if (data.empty() && nlines() == 1 && len(0) == 0) no_lines_ = true;
    std::vector<std::string> add;
    size_t s = 0;
    while (s < data.size()) {
        size_t e = data.find('\n', s);
        if (e == std::string::npos) {
            add.push_back(data.substr(s));
            break;
        }
        add.push_back(data.substr(s, e - s));
        s = e + 1;
    }
    replace(at, 0, add);
    return true;
}

bool Editor::write_file(const std::string& name, int y1, int y2) {
    int fd = ::open(name.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        message("Can't write \"" + name + "\": " + strerror(errno), true);
        return false;
    }
    std::string data;
    if (!no_lines_)
        for (int y = y1; y <= y2; y++) data += line(y) + "\n";
    const char* p = data.data();
    size_t left = data.size();
    while (left) {
        ssize_t n = ::write(fd, p, left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            close(fd);
            message("Write error on \"" + name + "\"", true);
            return false;
        }
        p += n;
        left -= n;
    }
    close(fd);
    message("\"" + name + "\" " + std::to_string(y2 - y1 + 1) + "L, " + std::to_string(data.size()) + "B written");
    return true;
}

void Editor::file_info() {
    std::string name = file_.empty() ? "[No Name]" : file_;
    int pct = nlines() ? (cur_.y + 1) * 100 / nlines() : 0;
    message("\"" + name + "\"" + (dirty() ? " [Modified]" : "") + " " + std::to_string(nlines()) + " lines --" + std::to_string(pct) + "%--");
}

void Editor::open(const std::string& name, const std::string& start) {
    file_ = name;
    if (!name.empty()) {
        long bytes = 0;
        if (read_file(name, 0, &bytes)) {
            // The empty line read_file's text went before.
            if (nlines() > 1) lines_.pop_back();
            message("\"" + name + "\" " + std::to_string(nlines()) + "L, " + std::to_string(bytes) + "B");
        } else if (msg_.empty()) {
            message("\"" + name + "\" [New File]");
        }
    }
    if (!start.empty()) {
        if (start == "+") set_cursor({ nlines() - 1, 0 });
        else if (start[1] == '/') {
            last_search_ = start.substr(2);
            if (auto p = search(last_search_, true, { nlines() - 1, len(nlines() - 1) }, true)) set_cursor(*p);
        } else set_cursor({ std::clamp(atoi(start.c_str() + 1) - 1, 0, nlines() - 1), 0 });
        cur_.x = first_nonblank(cur_.y);
    }
}

// ---- the screen --------------------------------------------------------------------

int Editor::gutter() const {
    if (!number_) return 0;
    int digits = (int)std::to_string(nlines()).size();
    return std::max(digits, 3) + 1;
}

void Editor::scroll() {
    int rows = text_rows();
    if (cur_.y < top_) top_ = cur_.y;
    if (cur_.y >= top_ + rows) top_ = cur_.y - rows + 1;
    top_ = std::clamp(top_, 0, std::max(nlines() - 1, 0));
    int width = term.cols - gutter();
    int col = col_of(cur_.y, cur_.x);
    if (col < left_) left_ = std::max(col - width / 4, 0);
    if (col >= left_ + width) left_ = col - width + width / 4 + 1;
}

// Line y as it shows from column left_, `width` wide, with the bytes
// sel_a..sel_b in reverse video.
std::string Editor::render_line(int y, int width, int sel_a, int sel_b) const {
    const std::string& s = lines_[y];
    std::string out;
    int col = 0;
    bool rev = false;
    auto set_rev = [&](bool on) {
        if (on != rev) out += on ? "\x1b[7m" : "\x1b[27m";
        rev = on;
    };
    auto cell = [&](std::string_view text, bool selected, bool special) {
        if (col >= left_ && col < left_ + width) {
            set_rev(selected);
            if (special) out += "\x1b[34m";
            out += text;
            if (special) out += "\x1b[39m";
        }
        col++;
    };
    for (int x = 0; x < (int)s.size();) {
        int nx = next_char(y, x);
        bool sel = x >= sel_a && x < sel_b;
        unsigned char c = s[x];
        if (c == '\t' && !list_) {
            int w = tabstop_ - col % tabstop_;
            for (int i = 0; i < w; i++) cell(" ", sel, false);
        } else if (c < 32 || c == 127) {
            char t[2] = { '^', char(c == 127 ? '?' : c + '@') };
            cell(std::string_view(t, 1), sel, true);
            cell(std::string_view(t + 1, 1), sel, true);
        } else if (c >= 0x80 && decode(s, x, &nx) >= RAW_BYTE) {
            nx = x + 1;
            cell("?", sel, true);
        } else {
            cell(std::string_view(s).substr(x, nx - x), sel, false);
        }
        x = nx;
        if (col >= left_ + width) break;
    }
    // A selected line's end shows as one selected space.
    if (sel_b > (int)s.size() && col >= left_ && col < left_ + width) {
        set_rev(true);
        out += ' ';
    }
    if (list_ && col >= left_ && col < left_ + width) {
        set_rev(false);
        out += "\x1b[34m$\x1b[39m";
    }
    set_rev(false);
    return out;
}

void Editor::draw(std::string_view cmdline, int cmd_col) {
    // Keys queued (., @, :normal) are done before anything shows.
    if (!feed_.empty()) return;
    if (resized) {
        resized = 0;
        term.query_size();
        full_redraw_ = true;
    }
    clamp();
    scroll();
    int rows = term.rows, g = gutter();
    int width = std::max(term.cols - g, 1);
    bool visual = mode_ == Mode::Visual || mode_ == Mode::VisualLine;
    auto [sa, sb] = visual ? selection() : std::pair<Pos, Pos> {};
    std::vector<std::string> frame(rows);
    for (int r = 0; r < text_rows(); r++) {
        int y = top_ + r;
        if (y >= nlines()) {
            frame[r] = "\x1b[34m~\x1b[39m";
            continue;
        }
        std::string& f = frame[r];
        if (g) {
            char num[16];
            snprintf(num, sizeof num, "%*d ", g - 1, y + 1);
            f += "\x1b[33m";
            f += num;
            f += "\x1b[39m";
        }
        int a = INT_MAX, b = INT_MIN;
        if (visual && y >= sa.y && y <= sb.y) {
            if (mode_ == Mode::VisualLine) {
                a = 0;
                b = len(y) + 1;
            } else {
                a = y == sa.y ? sa.x : 0;
                b = y == sb.y ? (sb.x < len(y) ? next_char(y, sb.x) : len(y) + 1) : len(y) + 1;
            }
        }
        f += render_line(y, width, a, b);
    }
    // The status line.
    std::string status;
    int cursor_row = cur_.y - top_ + 1, cursor_col = col_of(cur_.y, cur_.x) - left_ + g + 1;
    if (cmd_col >= 0) {
        auto keys = keys_of(cmdline);
        int skip = std::max(0, (int)keys.size() - (term.cols - 1));
        std::string shown;
        for (size_t i = skip; i < keys.size(); i++) shown += keys[i] < 32 ? "^" + utf8(keys[i] + '@') : utf8(keys[i]);
        status = shown;
        cursor_row = rows;
        cursor_col = std::min(cmd_col - skip, term.cols - 1) + 1;
    } else {
        std::string left;
        if (!msg_.empty()) left = msg_;
        else if (mode_ == Mode::Insert) left = "-- INSERT --";
        else if (mode_ == Mode::Replace) left = "-- REPLACE --";
        else if (mode_ == Mode::Visual) left = "-- VISUAL --";
        else if (mode_ == Mode::VisualLine) left = "-- VISUAL LINE --";
        if (recording_ && msg_.empty()) left += (left.empty() ? "" : " ") + std::string("recording @") + utf8(recording_);
        char right[64];
        int col = col_of(cur_.y, cur_.x) + 1;
        int bytecol = cur_.x + 1;
        if (bytecol != col) snprintf(right, sizeof right, "%d,%d-%d", cur_.y + 1, bytecol, col);
        else snprintf(right, sizeof right, "%d,%d", cur_.y + 1, col);
        std::string r = right;
        auto lk = keys_of(left);
        int room = term.cols - 1;
        if ((int)lk.size() > room) {
            left.clear();
            for (int i = 0; i < room; i++) left += utf8(lk[i]);
            lk.resize(room);
        }
        int pad = room - (int)lk.size() - (int)r.size();
        if (msg_error_ && !msg_.empty()) status = "\x1b[37;41m" + left + "\x1b[m";
        else status = left;
        if (pad >= 2) status += std::string(pad, ' ') + r;
    }
    frame[rows - 1] = status;
    // Only the lines that changed go out.
    std::string out = "\x1b[?25l";
    if (full_redraw_ || frame_.size() != frame.size()) {
        out += "\x1b[H\x1b[2J";
        frame_.assign(frame.size(), "\x01");
        full_redraw_ = false;
    }
    for (int r = 0; r < rows; r++) {
        if (frame[r] == frame_[r]) continue;
        out += "\x1b[" + std::to_string(r + 1) + ";1H" + frame[r] + "\x1b[K";
        frame_[r] = frame[r];
    }
    out += "\x1b[" + std::to_string(cursor_row) + ";" + std::to_string(std::max(cursor_col, 1)) + "H\x1b[?25h";
    term.write(out);
}

void Editor::run() {
    while (!quit_) {
        draw();
        try {
            normal();
        } catch (Fail&) {
            if (quit_) break;
            // A command that couldn't be done: drop what's queued (a macro
            // stops at its first failure), and beep.
            feed_.clear();
            if (change_depth_ > 0) {
                change_depth_ = 1;
                end_change();
            }
            mode_ = Mode::Normal;
            clamp();
            if (msg_.empty() || !msg_error_) term.write("\x07");
        } catch (std::exception& e) {
            // A bug: say so, but keep the text.
            feed_.clear();
            change_depth_ = std::min(change_depth_, 1);
            if (change_depth_) end_change();
            mode_ = Mode::Normal;
            clamp();
            message(std::string("vi: internal error: ") + e.what(), true);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string file, start;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a[0] == '+') start = a;
        else if (a == "--") {
            if (i + 1 < argc) file = argv[++i];
        } else if (a[0] == '-' && a.size() > 1) {
            fprintf(stderr, "usage: vi [+N | +/pattern | +] [file]\n");
            return 2;
        } else if (file.empty()) {
            file = a;
        }
    }
    setlocale(LC_CTYPE, "");
    Editor ed;
    term.start();
    std::atexit([] { term.stop(); });
    ed.open(file, start);
    ed.run();
    term.stop();
    return 0;
}
