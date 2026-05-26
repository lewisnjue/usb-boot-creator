#include <gtk/gtk.h>
#include <string>
#include <vector>
#include <sstream>
#include <fstream>
#include <cstdio>
#include <memory>
#include <array>
#include <cstring>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/wait.h>

namespace fs = std::filesystem;

// ─────────────────────────────────────────────
//  App State
// ─────────────────────────────────────────────
struct AppState {
    GtkWidget *window;
    GtkWidget *disk_combo;
    GtkWidget *iso_entry;
    GtkWidget *browse_btn;
    GtkWidget *refresh_btn;
    GtkWidget *write_btn;
    GtkWidget *progress_bar;
    GtkWidget *status_label;
    GtkWidget *log_view;
    GtkTextBuffer *log_buffer;
    GtkWidget *disk_info_label;
    GtkWidget *iso_info_label;

    std::string selected_disk;
    std::string selected_iso;
    volatile gboolean writing = FALSE;
};

static AppState app;

// ─────────────────────────────────────────────
//  Helpers
// ─────────────────────────────────────────────
static std::string exec_cmd(const std::string &cmd) {
    char buf[512];
    std::string result;
    FILE *pipe = popen(cmd.c_str(), "r");
    if (!pipe) return "";
    while (fgets(buf, sizeof(buf), pipe))
        result += buf;
    pclose(pipe);
    return result;
}

static bool has_command(const std::string &name) {
    return !exec_cmd("command -v " + name + " 2>/dev/null").empty();
}

static std::string escape_markup(const std::string &text) {
    gchar *escaped = g_markup_escape_text(text.c_str(), text.size());
    std::string result(escaped);
    g_free(escaped);
    return result;
}

static std::string shell_quote(const std::string &text) {
    std::string escaped = "'";
    for (char c : text) {
        if (c == '\'')
            escaped += "'\"'\"'";
        else
            escaped += c;
    }
    escaped += "'";
    return escaped;
}

static void append_log(const std::string &msg) {
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(app.log_buffer, &end);
    gtk_text_buffer_insert(app.log_buffer, &end, (msg + "\n").c_str(), -1);
    GtkTextMark *mark = gtk_text_buffer_get_mark(app.log_buffer, "insert");
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(app.log_view), mark, 0.0, FALSE, 0, 1.0);
}

static void set_status(const std::string &msg, const std::string &color = "#a8b2d8") {
    std::string markup = "<span color='" + escape_markup(color) + "'>" + escape_markup(msg) + "</span>";
    gtk_label_set_markup(GTK_LABEL(app.status_label), markup.c_str());
}

static bool is_root_user() {
    return geteuid() == 0;
}

static bool is_regular_file(const std::string &path) {
    std::error_code ec;
    return fs::exists(path, ec) && fs::is_regular_file(path, ec);
}

static bool is_block_device(const std::string &path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISBLK(st.st_mode);
}

// ─────────────────────────────────────────────
//  Disk Detection
// ─────────────────────────────────────────────
struct DiskInfo {
    std::string path;
    std::string model;
    std::string size;
    std::string type;
};

static std::vector<DiskInfo> get_disks() {
    std::vector<DiskInfo> disks;
    std::string out = exec_cmd("lsblk -d -P -o NAME,SIZE,MODEL,TRAN,TYPE 2>/dev/null");
    if (out.empty()) return disks;

    std::istringstream ss(out);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.empty()) continue;

        auto read_field = [&](const std::string &key) {
            std::string needle = key + "=\"";
            size_t start = line.find(needle);
            if (start == std::string::npos) return std::string();
            start += needle.size();
            size_t end = line.find('"', start);
            return end == std::string::npos ? std::string() : line.substr(start, end - start);
        };

        std::string name = read_field("NAME");
        std::string size = read_field("SIZE");
        std::string model = read_field("MODEL");
        std::string tran = read_field("TRAN");
        std::string type = read_field("TYPE");

        if (name.empty() || type != "disk") continue;

        DiskInfo disk;
        disk.path = "/dev/" + name;
        disk.model = model.empty() ? "Unknown" : model;
        disk.size = size.empty() ? "Unknown" : size;
        disk.type = tran.empty() ? "Unknown" : tran;
        disks.push_back(disk);
    }
    return disks;
}

// ─────────────────────────────────────────────
//  Refresh Disk List
// ─────────────────────────────────────────────
static void refresh_disks(GtkWidget*, gpointer) {
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app.disk_combo));
    app.selected_disk.clear();
    auto disks = get_disks();
    if (disks.empty()) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.disk_combo), "No drives detected");
        gtk_widget_set_sensitive(app.disk_combo, FALSE);
        gtk_widget_set_sensitive(app.write_btn, FALSE);
        gtk_label_set_text(GTK_LABEL(app.disk_info_label), "No drives found. Try running with sudo or use a different USB port.");
        append_log("⚠  No drives detected. Ensure lsblk is available and run with sufficient permissions.");
    } else {
        for (auto &d : disks) {
            std::string entry = d.path + "  [" + d.size + "]  " + d.model;
            if (!d.type.empty()) entry += "  (" + d.type + ")";
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.disk_combo), entry.c_str());
        }
        gtk_combo_box_set_active(GTK_COMBO_BOX(app.disk_combo), 0);
        gtk_widget_set_sensitive(app.disk_combo, TRUE);
        gtk_widget_set_sensitive(app.write_btn, TRUE);
        append_log("✔  Found " + std::to_string(disks.size()) + " drive(s).");
    }
}

// ─────────────────────────────────────────────
//  Disk Selection Changed
// ─────────────────────────────────────────────
static void on_disk_changed(GtkComboBox *combo, gpointer) {
    gchar *text = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo));
    if (!text) {
        app.selected_disk.clear();
        return;
    }
    std::string entry(text);
    g_free(text);

    if (entry.rfind("/dev/", 0) == 0) {
        size_t sp = entry.find(' ');
        app.selected_disk = (sp != std::string::npos) ? entry.substr(0, sp) : entry;

        std::string detail_cmd = "lsblk -d -o NAME,SIZE,MODEL,VENDOR,TRAN,TYPE,FSTYPE " + app.selected_disk + " 2>/dev/null";
        std::string details = exec_cmd(detail_cmd);
        if (details.empty())
            gtk_label_set_text(GTK_LABEL(app.disk_info_label), "Unable to load disk details.");
        else
            gtk_label_set_text(GTK_LABEL(app.disk_info_label), details.c_str());

        append_log("→ Selected disk: " + app.selected_disk);
    } else {
        app.selected_disk.clear();
    }
}

// ─────────────────────────────────────────────
//  ISO Browse
// ─────────────────────────────────────────────
static void on_browse_iso(GtkWidget*, gpointer) {
    GtkWidget *dialog = gtk_file_chooser_dialog_new(
        "Select ISO Image", GTK_WINDOW(app.window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Open", GTK_RESPONSE_ACCEPT, NULL);

    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "ISO Images (*.iso, *.img)");
    gtk_file_filter_add_pattern(filter, "*.iso");
    gtk_file_filter_add_pattern(filter, "*.img");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);

    GtkFileFilter *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All Files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all);

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char *filename = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (filename) {
            app.selected_iso = filename;
            gtk_entry_set_text(GTK_ENTRY(app.iso_entry), filename);
            g_free(filename);

            if (is_regular_file(app.selected_iso)) {
                std::string size_str = exec_cmd("du -h '" + app.selected_iso + "' 2>/dev/null | awk '{print $1}'");
                while (!size_str.empty() && (size_str.back() == '\n' || size_str.back() == '\r'))
                    size_str.pop_back();
                gtk_label_set_text(GTK_LABEL(app.iso_info_label), ("Size: " + size_str).c_str());
                append_log("✔  ISO selected: " + app.selected_iso + "  (" + size_str + ")");
            } else {
                gtk_label_set_text(GTK_LABEL(app.iso_info_label), "Selected file is not a readable ISO image.");
                append_log("⚠  Selected file is not a regular ISO image: " + app.selected_iso);
            }
        }
    }
    gtk_widget_destroy(dialog);
}

static void on_iso_entry_changed(GtkEntry *entry, gpointer) {
    app.selected_iso = gtk_entry_get_text(entry);
}

// ─────────────────────────────────────────────
//  Write Thread Progress
// ─────────────────────────────────────────────
struct WriteData {
    std::string iso;
    std::string disk;
};

// We use a pipe-monitoring approach: run dd with status=progress and parse stderr
static gboolean update_progress_ui(gpointer /*user_data*/) {
    // Just pulse the bar while writing
    if (app.writing) {
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(app.progress_bar));
    }
    return app.writing ? (gboolean)G_SOURCE_CONTINUE : (gboolean)G_SOURCE_REMOVE;
}

static void write_thread(WriteData *wd) {
    std::string iso = wd->iso;
    std::string disk = wd->disk;
    delete wd;

    // Build the dd command with progress tracking
    // We redirect stderr to a temp file to capture progress
    std::string tmp_log = "/tmp/dd_progress_" + std::to_string(getpid()) + ".log";
    std::string dd_command = is_root_user() ? "dd" : "pkexec dd";
    if (!is_root_user() && !has_command("pkexec")) {
        append_log("✘  pkexec is not available. Run the application as root or install policykit.");
        return;
    }
    std::string cmd = dd_command + " if=" + shell_quote(iso) + " of=" + shell_quote(disk) +
                      " bs=4M status=progress conv=fsync 2>" + shell_quote(tmp_log) +
                      " ; echo EXIT_CODE:$? >>" + shell_quote(tmp_log);

    FILE *proc = popen(cmd.c_str(), "r");

    // Monitor log file in a loop
    bool done = false;
    int exit_code = -1;
    while (!done) {
        g_usleep(800000); // 800ms

        std::ifstream log(tmp_log);
        if (log.is_open()) {
            std::string all_log((std::istreambuf_iterator<char>(log)),
                                 std::istreambuf_iterator<char>());
            // Check for exit code
            size_t ec_pos = all_log.rfind("EXIT_CODE:");
            if (ec_pos != std::string::npos) {
                std::string ec_str = all_log.substr(ec_pos + 10);
                // trim
                while (!ec_str.empty() && (ec_str.back() == '\n' || ec_str.back() == '\r' || ec_str.back() == ' '))
                    ec_str.pop_back();
                exit_code = std::stoi(ec_str.empty() ? "1" : ec_str);
                done = true;
            }

            // Extract last progress line
            size_t last_nl = all_log.rfind('\r');
            if (last_nl == std::string::npos) last_nl = all_log.rfind('\n');
            std::string progress_line;
            if (last_nl != std::string::npos) {
                progress_line = all_log.substr(last_nl + 1);
                // Find a line with bytes info
                size_t prev = all_log.rfind('\r', last_nl > 0 ? last_nl-1 : 0);
                if (prev != std::string::npos)
                    progress_line = all_log.substr(prev+1, last_nl - prev - 1);
            }
            if (!progress_line.empty() && progress_line.find("bytes") != std::string::npos) {
                // Post to UI thread
                gchar *msg = g_strdup(progress_line.c_str());
                g_idle_add([](gpointer d) -> gboolean {
                    append_log(std::string("  ") + (char*)d);
                    g_free(d);
                    return G_SOURCE_REMOVE;
                }, msg);
            }
        }
    }

    if (proc) pclose(proc);
    remove(tmp_log.c_str());

    // Sync
    // Flush kernel write buffers
    if (fork() == 0) { execl("/bin/sync", "sync", (char*)nullptr); _exit(0); }
    wait(nullptr);

    bool success = (exit_code == 0);
    gboolean *ok = new gboolean(success ? TRUE : FALSE);
    g_idle_add([](gpointer d) -> gboolean {
        bool ok = *(gboolean*)d;
        delete (gboolean*)d;
        app.writing = FALSE;
        gtk_widget_set_sensitive(app.write_btn, TRUE);
        gtk_widget_set_sensitive(app.disk_combo, TRUE);
        gtk_widget_set_sensitive(app.iso_entry, TRUE);
        gtk_widget_set_sensitive(app.browse_btn, TRUE);
        gtk_widget_set_sensitive(app.refresh_btn, TRUE);

        if (ok) {
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app.progress_bar), 1.0);
            gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), "Complete!");
            set_status("✔  Write complete! Bootable USB is ready.", "#a8ff78");
            append_log("═══════════════════════════════════════");
            append_log("  ✔  SUCCESS — Bootable USB created!");
            append_log("═══════════════════════════════════════");

            GtkWidget *msg = gtk_message_dialog_new(GTK_WINDOW(app.window),
                GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
                "✔ Bootable USB created successfully!\n\nYou can safely remove the drive.");
            gtk_dialog_run(GTK_DIALOG(msg));
            gtk_widget_destroy(msg);
        } else {
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app.progress_bar), 0.0);
            gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), "Failed");
            set_status("✘  Write failed. Check log and permissions.", "#ff6b6b");
            append_log("═══════════════════════════════════════");
            append_log("  ✘  FAILED — Check permissions & disk.");
            append_log("═══════════════════════════════════════");

            GtkWidget *msg = gtk_message_dialog_new(GTK_WINDOW(app.window),
                GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
                "Write failed!\n\nTips:\n• Run with: sudo ./usb_creator\n• Ensure the disk is not mounted\n• Verify ISO path is correct");
            gtk_dialog_run(GTK_DIALOG(msg));
            gtk_widget_destroy(msg);
        }
        return G_SOURCE_REMOVE;
    }, ok);
}

// ─────────────────────────────────────────────
//  Write Button Clicked
// ─────────────────────────────────────────────
static void on_write_clicked(GtkWidget*, gpointer) {
    if (app.writing) return;
    if (app.selected_disk.empty() || app.selected_disk.rfind("/dev/", 0) != 0) {
        set_status("✘  Please select a valid target disk.", "#ff6b6b");
        GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app.window),
            GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_WARNING, GTK_BUTTONS_OK,
            "Please select a target disk from the dropdown.");
        gtk_dialog_run(GTK_DIALOG(d)); gtk_widget_destroy(d);
        return;
    }

    // Update iso from entry in case typed manually
    app.selected_iso = gtk_entry_get_text(GTK_ENTRY(app.iso_entry));
    if (app.selected_iso.empty()) {
        set_status("✘  Please select an ISO image.", "#ff6b6b");
        GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app.window),
            GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_WARNING, GTK_BUTTONS_OK,
            "Please select an ISO image file.");
        gtk_dialog_run(GTK_DIALOG(d)); gtk_widget_destroy(d);
        return;
    }

    // Check ISO exists
    if (!is_regular_file(app.selected_iso)) {
        set_status("✘  ISO file not found.", "#ff6b6b");
        GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app.window),
            GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
            "ISO file not found:\n%s", app.selected_iso.c_str());
        gtk_dialog_run(GTK_DIALOG(d)); gtk_widget_destroy(d);
        return;
    }

    if (!is_block_device(app.selected_disk)) {
        set_status("✘  Selected target is not a valid block device.", "#ff6b6b");
        GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app.window),
            GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
            "Selected target is not a valid block device:\n%s", app.selected_disk.c_str());
        gtk_dialog_run(GTK_DIALOG(d)); gtk_widget_destroy(d);
        return;
    }

    if (!is_root_user() && !has_command("pkexec")) {
        set_status("✘  pkexec is required to perform disk writes.", "#ff6b6b");
        GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app.window),
            GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
            "This application needs root privileges to write the ISO image.\nPlease install policykit or launch as root.");
        gtk_dialog_run(GTK_DIALOG(d)); gtk_widget_destroy(d);
        return;
    }

    // Confirm dialog — DESTRUCTIVE WARNING
    std::string warn = "⚠ WARNING: ALL DATA ON " + app.selected_disk +
                       " WILL BE PERMANENTLY ERASED!\n\n"
                       "ISO: " + app.selected_iso + "\n"
                       "Disk: " + app.selected_disk + "\n\n"
                       "This operation cannot be undone.\n"
                       "Are you absolutely sure you want to continue?";

    GtkWidget *confirm = gtk_message_dialog_new(GTK_WINDOW(app.window),
        GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_WARNING,
        GTK_BUTTONS_YES_NO, "%s", warn.c_str());
    gtk_window_set_title(GTK_WINDOW(confirm), "Confirm Write — DATA LOSS");

    gint response = gtk_dialog_run(GTK_DIALOG(confirm));
    gtk_widget_destroy(confirm);
    if (response != GTK_RESPONSE_YES) return;

    // Start writing
    app.writing = TRUE;
    gtk_widget_set_sensitive(app.write_btn, FALSE);
    gtk_widget_set_sensitive(app.disk_combo, FALSE);
    gtk_widget_set_sensitive(app.iso_entry, FALSE);
    gtk_widget_set_sensitive(app.browse_btn, FALSE);
    gtk_widget_set_sensitive(app.refresh_btn, FALSE);

    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), "Writing…");
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app.progress_bar), 0.0);
    set_status("⟳  Writing ISO to disk…", "#ffd700");

    append_log("═══════════════════════════════════════");
    append_log("  Starting write operation");
    append_log("  ISO : " + app.selected_iso);
    append_log("  Disk: " + app.selected_disk);
    append_log("  Cmd : dd if='" + app.selected_iso + "' of='" + app.selected_disk + "' bs=4M status=progress conv=fsync");
    append_log("═══════════════════════════════════════");

    // Pulse timer
    g_timeout_add(400, update_progress_ui, nullptr);

    // Launch thread
    WriteData *wd = new WriteData{app.selected_iso, app.selected_disk};
    g_thread_unref(g_thread_new("usb-write", [](gpointer data) -> gpointer {
        write_thread(static_cast<WriteData*>(data));
        return nullptr;
    }, wd));
}

// ─────────────────────────────────────────────
//  Build UI
// ─────────────────────────────────────────────
static void apply_css() {
    GtkCssProvider *provider = gtk_css_provider_new();
    const char *css = R"(
* {
    font-family: 'JetBrains Mono', 'Fira Code', 'Monospace', monospace;
}
window {
    background-color: #0d1117;
}
.header-box {
    background: linear-gradient(135deg, #161b22 0%, #0d1117 100%);
    border-bottom: 1px solid #30363d;
    padding: 16px 24px;
}
.header-title {
    font-size: 22px;
    font-weight: 700;
    color: #58a6ff;
    letter-spacing: 2px;
}
.header-sub {
    font-size: 11px;
    color: #6e7681;
    letter-spacing: 1px;
}
.panel {
    background-color: #161b22;
    border: 1px solid #30363d;
    border-radius: 8px;
    padding: 16px;
    margin: 6px;
}
.section-label {
    font-size: 10px;
    font-weight: 700;
    color: #58a6ff;
    letter-spacing: 3px;
    margin-bottom: 6px;
}
.info-label {
    font-size: 10px;
    color: #6e7681;
    font-family: monospace;
}
entry {
    background-color: #0d1117;
    color: #c9d1d9;
    border: 1px solid #30363d;
    border-radius: 6px;
    padding: 8px 10px;
    font-size: 12px;
}
entry:focus {
    border-color: #58a6ff;
    box-shadow: 0 0 0 2px rgba(88,166,255,0.2);
}
combobox button {
    background-color: #0d1117;
    color: #c9d1d9;
    border: 1px solid #30363d;
    border-radius: 6px;
    padding: 8px 10px;
    font-size: 12px;
}
combobox button:hover {
    border-color: #58a6ff;
    background-color: #161b22;
}
.btn-primary {
    background: linear-gradient(135deg, #238636 0%, #2ea043 100%);
    color: #ffffff;
    border: 1px solid #2ea043;
    border-radius: 8px;
    font-size: 13px;
    font-weight: 700;
    padding: 10px 20px;
    letter-spacing: 1px;
    transition: all 200ms;
}
.btn-primary:hover {
    background: linear-gradient(135deg, #2ea043 0%, #3fb950 100%);
    box-shadow: 0 0 12px rgba(46,160,67,0.4);
}
.btn-primary:disabled {
    background: #21262d;
    color: #6e7681;
    border-color: #30363d;
}
.btn-secondary {
    background-color: #21262d;
    color: #c9d1d9;
    border: 1px solid #30363d;
    border-radius: 6px;
    font-size: 11px;
    padding: 6px 12px;
}
.btn-secondary:hover {
    background-color: #30363d;
    border-color: #58a6ff;
    color: #58a6ff;
}
.btn-danger {
    background: linear-gradient(135deg, #da3633 0%, #f85149 100%);
    color: #ffffff;
    border: 1px solid #f85149;
    border-radius: 8px;
    font-size: 14px;
    font-weight: 800;
    padding: 12px 32px;
    letter-spacing: 2px;
}
.btn-danger:hover {
    background: linear-gradient(135deg, #f85149 0%, #ff7b72 100%);
    box-shadow: 0 0 16px rgba(248,81,73,0.5);
}
.btn-danger:disabled {
    background: #21262d;
    color: #6e7681;
    border-color: #30363d;
}
progressbar {
    border-radius: 4px;
}
progressbar trough {
    background-color: #21262d;
    border: 1px solid #30363d;
    border-radius: 4px;
    min-height: 18px;
}
progressbar progress {
    background: linear-gradient(90deg, #238636, #3fb950);
    border-radius: 4px;
}
.log-view {
    background-color: #0d1117;
    color: #8b949e;
    font-family: 'JetBrains Mono', 'Fira Code', monospace;
    font-size: 11px;
    border: 1px solid #21262d;
    border-radius: 6px;
    padding: 8px;
}
.status-bar {
    background-color: #161b22;
    border-top: 1px solid #30363d;
    padding: 6px 16px;
}
separator {
    background-color: #30363d;
    min-height: 1px;
}
scrolledwindow {
    border: none;
}
)";
    gtk_css_provider_load_from_data(provider, css, -1, nullptr);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}

static GtkWidget* make_label(const char *text, const char *css_class) {
    GtkWidget *l = gtk_label_new(text);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), css_class);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    return l;
}

static void activate(GtkApplication *gapp, gpointer) {
    apply_css();

    // Window
    app.window = gtk_application_window_new(gapp);
    gtk_window_set_title(GTK_WINDOW(app.window), "USB Boot Creator");
    gtk_window_set_default_size(GTK_WINDOW(app.window), 720, 620);
    gtk_window_set_resizable(GTK_WINDOW(app.window), TRUE);
    gtk_container_set_border_width(GTK_CONTAINER(app.window), 0);

    GtkWidget *root_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(app.window), root_vbox);

    // ── Header ──
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(header), "header-box");
    GtkWidget *title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title),
        "<span font='22' weight='ultrabold' color='#58a6ff'>⚡ USB BOOT CREATOR</span>");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    GtkWidget *subtitle = gtk_label_new("Write ISO images to USB drives · Powered by dd");
    gtk_style_context_add_class(gtk_widget_get_style_context(subtitle), "header-sub");
    gtk_widget_set_halign(subtitle, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(header), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(header), subtitle, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root_vbox), header, FALSE, FALSE, 0);

    // ── Main content ──
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(content), 8);
    gtk_box_pack_start(GTK_BOX(root_vbox), content, TRUE, TRUE, 0);

    // ── Target Disk Panel ──
    GtkWidget *disk_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(disk_panel), "panel");

    GtkWidget *disk_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *disk_lbl = make_label("TARGET DISK", "section-label");
    gtk_box_pack_start(GTK_BOX(disk_header), disk_lbl, TRUE, TRUE, 0);

    app.refresh_btn = gtk_button_new_with_label("⟳ Refresh");
    gtk_style_context_add_class(gtk_widget_get_style_context(app.refresh_btn), "btn-secondary");
    g_signal_connect(app.refresh_btn, "clicked", G_CALLBACK(refresh_disks), nullptr);
    gtk_box_pack_end(GTK_BOX(disk_header), app.refresh_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(disk_panel), disk_header, FALSE, FALSE, 0);

    app.disk_combo = gtk_combo_box_text_new();
    gtk_widget_set_size_request(app.disk_combo, -1, 36);
    g_signal_connect(app.disk_combo, "changed", G_CALLBACK(on_disk_changed), nullptr);
    gtk_box_pack_start(GTK_BOX(disk_panel), app.disk_combo, FALSE, FALSE, 0);

    app.disk_info_label = gtk_label_new("Select a disk to see details");
    gtk_style_context_add_class(gtk_widget_get_style_context(app.disk_info_label), "info-label");
    gtk_widget_set_halign(app.disk_info_label, GTK_ALIGN_START);
    gtk_label_set_line_wrap(GTK_LABEL(app.disk_info_label), TRUE);
    gtk_box_pack_start(GTK_BOX(disk_panel), app.disk_info_label, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(content), disk_panel, FALSE, FALSE, 0);

    // ── ISO Image Panel ──
    GtkWidget *iso_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(iso_panel), "panel");

    GtkWidget *iso_lbl = make_label("SOURCE ISO IMAGE", "section-label");
    gtk_box_pack_start(GTK_BOX(iso_panel), iso_lbl, FALSE, FALSE, 0);

    GtkWidget *iso_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    app.iso_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app.iso_entry), "Path to ISO/IMG file…");
    g_signal_connect(app.iso_entry, "changed", G_CALLBACK(on_iso_entry_changed), nullptr);
    gtk_box_pack_start(GTK_BOX(iso_row), app.iso_entry, TRUE, TRUE, 0);

    app.browse_btn = gtk_button_new_with_label("Browse…");
    gtk_style_context_add_class(gtk_widget_get_style_context(app.browse_btn), "btn-secondary");
    g_signal_connect(app.browse_btn, "clicked", G_CALLBACK(on_browse_iso), nullptr);
    gtk_box_pack_start(GTK_BOX(iso_row), app.browse_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(iso_panel), iso_row, FALSE, FALSE, 0);

    app.iso_info_label = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(app.iso_info_label), "info-label");
    gtk_widget_set_halign(app.iso_info_label, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(iso_panel), app.iso_info_label, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(content), iso_panel, FALSE, FALSE, 0);

    // ── Progress Panel ──
    GtkWidget *prog_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(prog_panel), "panel");

    GtkWidget *prog_lbl = make_label("PROGRESS", "section-label");
    gtk_box_pack_start(GTK_BOX(prog_panel), prog_lbl, FALSE, FALSE, 0);

    app.progress_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(app.progress_bar), TRUE);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app.progress_bar), "Ready");
    gtk_box_pack_start(GTK_BOX(prog_panel), app.progress_bar, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(content), prog_panel, FALSE, FALSE, 0);

    // ── Log Panel ──
    GtkWidget *log_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(log_panel), "panel");
    GtkWidget *log_lbl = make_label("OPERATION LOG", "section-label");
    gtk_box_pack_start(GTK_BOX(log_panel), log_lbl, FALSE, FALSE, 0);

    GtkWidget *log_scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(log_scroll),
        GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(log_scroll, -1, 130);

    app.log_view = gtk_text_view_new();
    app.log_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app.log_view));
    gtk_text_view_set_editable(GTK_TEXT_VIEW(app.log_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(app.log_view), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app.log_view), GTK_WRAP_WORD_CHAR);
    gtk_style_context_add_class(gtk_widget_get_style_context(app.log_view), "log-view");
    gtk_container_add(GTK_CONTAINER(log_scroll), app.log_view);
    gtk_box_pack_start(GTK_BOX(log_panel), log_scroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(content), log_panel, TRUE, TRUE, 0);

    // ── Write Button ──
    GtkWidget *btn_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_halign(btn_box, GTK_ALIGN_CENTER);
    gtk_container_set_border_width(GTK_CONTAINER(btn_box), 8);

    app.write_btn = gtk_button_new_with_label("⚡  WRITE TO USB");
    gtk_style_context_add_class(gtk_widget_get_style_context(app.write_btn), "btn-danger");
    gtk_widget_set_size_request(app.write_btn, 240, 48);
    g_signal_connect(app.write_btn, "clicked", G_CALLBACK(on_write_clicked), nullptr);
    gtk_box_pack_start(GTK_BOX(btn_box), app.write_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(content), btn_box, FALSE, FALSE, 0);

    // ── Status bar ──
    GtkWidget *status_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(status_bar), "status-bar");

    app.status_label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(app.status_label),
        "<span color='#8b949e'>Ready — select a disk and ISO to begin</span>");
    gtk_widget_set_halign(app.status_label, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(status_bar), app.status_label, TRUE, TRUE, 0);

    GtkWidget *ver = gtk_label_new("v1.0");
    gtk_style_context_add_class(gtk_widget_get_style_context(ver), "info-label");
    gtk_box_pack_end(GTK_BOX(status_bar), ver, FALSE, FALSE, 0);

    gtk_box_pack_end(GTK_BOX(root_vbox), status_bar, FALSE, FALSE, 0);

    // Init
    gtk_widget_show_all(app.window);

    append_log("USB Boot Creator started.");
    append_log("Scanning for drives…");
    refresh_disks(nullptr, nullptr);
}

int main(int argc, char **argv) {
    GtkApplication *gapp = gtk_application_new("io.github.usb-creator", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(gapp, "activate", G_CALLBACK(activate), nullptr);
    int status = g_application_run(G_APPLICATION(gapp), argc, argv);
    g_object_unref(gapp);
    return status;
}
