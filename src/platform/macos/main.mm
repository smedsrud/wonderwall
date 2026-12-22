// WonderWall for macOS (development platform; product target later).
//
// What it does today:
//  - Admin View in a normal window, painted from the core's DisplayList
//    with a monospaced system font. This is where the Admin View UX is tried.
//  - Starts the profile's apps with the shared supervisor (POSIX process
//    groups) and, when WonderWall has the Accessibility permission, moves
//    each app's main window into its cell (AXUIElement).
//  - STOY as a screen-saver-level window of animated TV static; F10 or
//    Ctrl+Option+Cmd+0 opens Admin View; control FIFO and status file like the other platforms.
//
// Only system frameworks (AppKit, ApplicationServices). No libraries.

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <WebKit/WebKit.h> // web cells: pages shown by WonderWall itself, without a frame // RegisterEventHotKey: global F9/F10, no extra permission

#include "core/applet/applet.h"
#include "core/version.h"
#include "core/log/changes.h"
#include "core/log/status.h"
#include "core/log/watchdog.h"
#include "core/admin/admin_view.h"
#include "core/cli/config_cli.h"
#include "core/image/image.h"
#include "core/layout/fit.h"
#include "core/profile/profile.h"
#include "core/settings/settings.h"
#include "core/storage/profile_store.h"
#include "core/supervisor/supervisor.h"
#include "core/ui/audio_focus.h"
#include "core/ui/builtin.h"
#include "core/ui/clock.h"
#include "core/ui/globe.h"
#include "core/ui/incidents.h"
#include "core/ui/ticker.h"
#include "core/ui/typography.h"
#include "core/ui/video_places.h"
#include "platform/fs/native_file_system.h"

#include <filesystem>
#include <cerrno>
#include <charconv>
#include <string_view>
#include <climits>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <map>
#include <set>
#include <optional>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

static ww::ui::FontMetrics macMeasure(int size); // below, with the drawing

namespace {

using Clock = ww::Clock;

void log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    std::fprintf(stderr, "[wonderwall] ");
    std::vfprintf(stderr, fmt, args);
    std::fprintf(stderr, "\n");
    va_end(args);
}

// ---- state ---------------------------------------------------------------

ww::Profile profile;
ww::ProfileSource profileSource = ww::ProfileSource::Default;
std::string profileProblem;
std::string settingsLine = "settings missing";
ww::Settings loadedSettings;
std::string profilePath;
ww::NativeFileSystem pinFiles;
ww::AdminPin adminPin{pinFiles}; // the wait after wrong PINs lasts while WonderWall runs
std::string settingsPath;

// apps/ next to settings.json, the allowlist: the HTML applets (core/applet/applet.h).
std::string appletsFolder()
{
    std::error_code ec;
    const std::filesystem::path absolute = std::filesystem::absolute(settingsPath, ec);
    return ww::appletsFolderFor(ec ? settingsPath : absolute.string());
}
std::unique_ptr<ww::Watchdog> watchdog; // says in the log where the main loop hangs, if it does
std::string controlPath;
int controlFd = -1;
std::string controlBuffer;
bool stoyOn = false;
bool startScrambled = false; // --scrambled LOOK
bool stoyBeforeAdmin = false; // the whole screen was scrambled when Admin View opened: back on when it closes
ww::image::StoyStyle stoyStyle = ww::image::StoyStyle::Static; // "scramble on v1" changes it
bool selfTest = false;
bool keepOtherApps = false; // --keep-other-apps: do not hide other apps

struct WallCell : ww::ui::BuiltinCell { // the built-in tool it shows, if any
    int id = 0;
    pid_t pid = 0;       // process (group leader, or the app's pid) while running
    bool placed = false; // window moved into the cell at least once
    NSRunningApplication *app = nil; // set when started through Launch Services
    WKWebView *web = nil;            // set for a web cell (browser --app=URL)
    NSObject *webDelegate = nil;     // keeps the web view's delegate alive
    bool webExited = false;          // web cell stopped or its page process died
    NSButton *soundButton = nil;     // web cell: the speaker in its top left corner
    std::map<std::string, bool> soundFrames; // web cell: which of its frames plays sound
    bool builtinExited = false;        // the clock was stopped: reported like an exit
    std::chrono::steady_clock::time_point startedAt{}; // native apps: when Launch Services started it
    std::string webAddress;            // web cell: the source's address (where its video was is kept by it)
};

// The wall's content view: web cells are its subviews.
NSView *wallHost = nil;

// logo.png next to the profile: shown in every cell without an app.
NSImage *wallLogo = nil;

// The profile's folder, with a slash at the end: logo.png and pins.json are there.
std::string profileDir()
{
    const auto slash = profilePath.find_last_of('/');
    return slash == std::string::npos ? std::string() : profilePath.substr(0, slash + 1);
}

std::string logoPath()
{
    return profileDir() + "logo.png";
}

// A browser started with --app=URL is shown by WonderWall itself (WebKit):
// no window, no frame, just the page in its cell. Every other program runs
// as its own app, its windows held in the cell.
bool isWebCommand(const std::vector<std::string> &command)
{
    return !ww::browserAppUrl(command).empty();
}

// "/System/Applications/Notes.app" or ".../Notes.app/Contents/MacOS/Notes":
// returns the .app bundle path, or empty for a plain executable.
std::string appBundleOf(const std::string &program)
{
    const auto pos = program.find(".app");
    if (pos == std::string::npos)
        return {};
    const auto end = pos + 4;
    if (end == program.size() || program[end] == '/')
        return program.substr(0, end);
    return {};
}
std::vector<WallCell> cells;
// Which cell may be heard (at most one; at start none).
ww::ui::AudioFocus audioFocus;
// Cells fitted to the video they play, while the wall runs; the layout as
// saved, while the wall shows a fitted one (Admin View offers the change).
ww::fitting::VideoFit videoFit;
std::optional<ww::LayoutModel> layoutBeforeFit;
// Where the videos in web cells were, by source address: a page that loads
// again goes on from there. Kept in video-places.json next to the profile.
ww::ui::VideoPlaces videoPlaces;
bool videoPlacesDirty = false;

std::string videoPlacesPath()
{
    const auto slash = profilePath.find_last_of('/');
    return (slash == std::string::npos ? std::string() : profilePath.substr(0, slash + 1)) + "video-places.json";
}

void loadVideoPlaces()
{
    ww::NativeFileSystem fs;
    std::string text, error;
    if (fs.read(videoPlacesPath(), &text, &error))
        videoPlaces.fromJson(text, static_cast<std::int64_t>(std::time(nullptr)));
}

void saveVideoPlaces()
{
    if (!videoPlacesDirty)
        return;
    videoPlacesDirty = false;
    ww::NativeFileSystem fs;
    std::string error;
    if (!fs.writeAtomic(videoPlacesPath(), videoPlaces.toJson(), &error))
        log("video places: %s", error.c_str());
}

WallCell *findCell(int id)
{
    for (auto &cell : cells)
        if (cell.id == id)
            return &cell;
    return nullptr;
}

// With only web cells (and empty ones) WonderWall uses the whole screen and
// hides the menu bar and Dock while it is active. Native app windows cannot
// go under the menu bar, so with any of those the visible frame is used.
bool wallFullScreen()
{
    for (const auto &app : profile.apps) {
        if (!app.command.empty() && !isWebCommand(app.command) && !ww::ui::isClockCommand(app.command) &&
            !ww::ui::isCountdownCommand(app.command) && !ww::ui::isIncidentsCommand(app.command) &&
            !ww::ui::isGlobeCommand(app.command) && !ww::ui::isTickerCommand(app.command))
            return false;
    }
    return true;
}

// Height of the camera notch strip at the top of the screen (MacBooks since
// 2021), 0 on other screens. Nothing can be shown there, so the wall starts
// below it and the menu bar stays in it.
CGFloat notchHeight()
{
    if (@available(macOS 12.0, *))
        return [NSScreen mainScreen].safeAreaInsets.top;
    return 0;
}

// The wall's frame in Cocoa coordinates.
NSRect wallFrame()
{
    NSScreen *screen = [NSScreen mainScreen];
    if (!wallFullScreen())
        return screen.visibleFrame;
    NSRect frame = screen.frame;
    frame.size.height -= notchHeight();
    return frame;
}

// Cells use the wall's frame, in top-left-origin coordinates (the same
// convention as the Accessibility API).
ww::Rect screenArea()
{
    NSScreen *screen = [NSScreen mainScreen];
    const NSRect full = screen.frame;
    if (wallFullScreen()) {
        const int notch = static_cast<int>(std::ceil(notchHeight()));
        return {0, notch, static_cast<int>(full.size.width), static_cast<int>(full.size.height) - notch};
    }
    const NSRect visible = screen.visibleFrame;
    const int top = static_cast<int>(NSMaxY(full) - NSMaxY(visible));
    return {static_cast<int>(visible.origin.x), top, static_cast<int>(visible.size.width),
            static_cast<int>(visible.size.height)};
}

// ---- processes -------------------------------------------------------------

class PosixBackend final : public ww::ProcessBackend
{
public:
    bool start(int cellId, const std::vector<std::string> &command, std::string *error) override
    {
        WallCell *cell = findCell(cellId);
        if (!cell || command.empty())
            return false;
        if (const std::string url = ww::browserAppUrl(command); !url.empty())
            return startWeb(*cell, url, ww::wantsVideoFullscreen(command),
                            // an applet: what the Chromium flags let it reach
                            ww::browserNetwork(command),
                            error);
        if (ww::ui::isCountdownCommand(command)) { // drawn by the wall itself, no process
            std::time_t target = 0;
            if (!ww::ui::parseCountdownTarget(command[1], std::time(nullptr), &target, error))
                return false;
            cell->countdown = true;
            cell->countdownTarget = static_cast<double>(target);
            cell->countdownWindow = std::clamp(cell->countdownTarget - ww::ui::epochSeconds(), 0.0, 3600.0);
            cell->builtinExited = false;
            cell->pid = 0;
            cell->placed = true;
            [wallHost setNeedsDisplay:YES];
            log("cell %d: counting down to %s", cellId, ww::ui::countdownTargetLabel(target).c_str());
            return true;
        }
        if (ww::ui::isIncidentsCommand(command)) { // drawn by the wall itself, no process
            cell->incidents = true;
            cell->builtinExited = false;
            cell->pid = 0;
            cell->placed = true;
            [wallHost setNeedsDisplay:YES];
            log("cell %d: showing the days without incidents (none)", cellId);
            return true;
        }
        if (ww::ui::isClockCommand(command)) { // drawn by the wall itself, no process
            cell->clock = true;
            cell->clockTenths = ww::ui::clockShowsTenths(command);
            cell->builtinExited = false;
            cell->pid = 0;
            cell->placed = true;
            [wallHost setNeedsDisplay:YES];
            log("cell %d: showing the clock", cellId);
            return true;
        }
        if (ww::ui::isGlobeCommand(command)) { // drawn by the wall itself; pins.json read on each tick
            cell->globe = std::make_shared<ww::ui::GlobeSource>(command, profileDir());
            cell->builtinExited = false;
            cell->pid = 0;
            cell->placed = true;
            [wallHost setNeedsDisplay:YES];
            log("cell %d: showing the globe (pins: %s)", cellId, cell->globe->pinsPath().c_str());
            return true;
        }
        if (ww::ui::isTickerCommand(command)) { // drawn by the wall; feeds fetched on each tick
            cell->ticker = std::make_shared<ww::ui::TickerSource>(ww::ui::tickerUrls(command));
            cell->builtinExited = false;
            cell->pid = 0;
            cell->placed = true;
            [wallHost setNeedsDisplay:YES];
            log("cell %d: showing news from %zu feed(s)", cellId, command.size() - 1);
            return true;
        }
        const std::string bundle = appBundleOf(command.front());
        if (!bundle.empty())
            return startBundle(*cell, bundle, command, error);
        int report[2];
        if (pipe(report) != 0) {
            *error = std::string("pipe: ") + std::strerror(errno);
            return false;
        }
        fcntl(report[0], F_SETFD, FD_CLOEXEC);
        fcntl(report[1], F_SETFD, FD_CLOEXEC);
        const pid_t pid = fork();
        if (pid < 0) {
            *error = std::string("fork: ") + std::strerror(errno);
            close(report[0]);
            close(report[1]);
            return false;
        }
        if (pid == 0) {
            close(report[0]);
            setsid(); // own process group: stop signals the whole tree
            std::vector<char *> argv;
            for (const auto &arg : command)
                argv.push_back(const_cast<char *>(arg.c_str()));
            argv.push_back(nullptr);
            execvp(argv[0], argv.data());
            const int code = errno;
            [[maybe_unused]] ssize_t n = write(report[1], &code, sizeof code);
            _exit(127);
        }
        close(report[1]);
        int childErrno = 0;
        ssize_t n;
        do {
            n = read(report[0], &childErrno, sizeof childErrno);
        } while (n < 0 && errno == EINTR);
        close(report[0]);
        if (n == static_cast<ssize_t>(sizeof childErrno)) {
            waitpid(pid, nullptr, 0);
            *error = command[0] + ": " + std::strerror(childErrno);
            log("cell %d: cannot start %s", cellId, error->c_str());
            return false;
        }
        cell->pid = pid;
        cell->placed = false;
        log("cell %d: started pid %d (%s)", cellId, pid, command[0].c_str());
        return true;
    }

    // Mac apps start through Launch Services (NSWorkspace) as a new instance
    // per cell: running the binary inside the bundle directly makes some
    // apps (sandboxed ones such as Notes) quit at once.
    bool startBundle(WallCell &cell, const std::string &bundle, const std::vector<std::string> &command,
                     std::string *error)
    {
        NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:bundle.c_str()]];
        NSWorkspaceOpenConfiguration *config = [NSWorkspaceOpenConfiguration configuration];
        config.createsNewApplicationInstance = YES;
        config.activates = NO;
        NSMutableArray<NSString *> *arguments = [NSMutableArray array];
        for (std::size_t i = 1; i < command.size(); ++i)
            [arguments addObject:[NSString stringWithUTF8String:command[i].c_str()]];
        config.arguments = arguments;
        __block NSRunningApplication *started = nil;
        __block NSString *failure = nil;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [[NSWorkspace sharedWorkspace] openApplicationAtURL:url
                                              configuration:config
                                          completionHandler:^(NSRunningApplication *app, NSError *err) {
                                              started = app;
                                              failure = err.localizedDescription;
                                              dispatch_semaphore_signal(done);
                                          }];
        // The completion runs on a background queue, so waiting here is safe.
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC)) != 0) {
            *error = bundle + ": Launch Services did not answer within 20 s";
            return false;
        }
        if (!started) {
            *error = bundle + ": " + (failure ? std::string(failure.UTF8String) : std::string("could not open"));
            log("cell %d: cannot start %s", cell.id, error->c_str());
            return false;
        }
        cell.app = started;
        cell.startedAt = std::chrono::steady_clock::now();
        cell.pid = started.processIdentifier;
        cell.placed = false;
        log("cell %d: started %s (pid %d)", cell.id, bundle.c_str(), cell.pid);
        return true;
    }

    bool startWeb(WallCell &cell, const std::string &url, bool videoFullscreen, const ww::BrowserNetwork &network,
                  std::string *error);

    void requestStop(int cellId) override
    {
        WallCell *cell = findCell(cellId);
        if (!cell)
            return;
        if (cell->showsBuiltin())
            stopBuiltin(*cell);
        else if (cell->web)
            stopWeb(*cell);
        else if (cell->app)
            [cell->app terminate]; // polite: like Cmd+Q
        else if (cell->pid > 0)
            kill(-cell->pid, SIGTERM);
    }

    static void stopBuiltin(WallCell &cell)
    {
        cell.clearBuiltin();
        [wallHost setNeedsDisplay:YES];
        cell.builtinExited = true;
    }

    static void stopWeb(WallCell &cell)
    {
        [cell.web stopLoading];
        [cell.web removeFromSuperview];
        cell.web = nil;
        cell.soundButton = nil;
        cell.soundFrames.clear();
        audioFocus.forget(cell.id);
        videoFit.forget(cell.id);
        cell.webDelegate = nil;
        cell.webExited = true; // reported on the next tick, like a process exit
    }

    void forceStop(int cellId) override
    {
        WallCell *cell = findCell(cellId);
        if (!cell)
            return;
        if (cell->clock || cell->countdown || cell->incidents || cell->ticker || cell->globe)
            stopBuiltin(*cell);
        else if (cell->web)
            stopWeb(*cell);
        else if (cell->app)
            [cell->app forceTerminate];
        else if (cell->pid > 0)
            kill(-cell->pid, SIGKILL);
    }
};

} // namespace

namespace {
void showSound(WallCell &cell);
void showSoundEverywhere();
void fitVideo(int cellId, double shape);
bool playsSound(const WallCell &cell)
{
    for (const auto &frame : cell.soundFrames)
        if (frame.second)
            return true;
    return false;
}
} // namespace

// One fetch of a feed, a logo or a playlist: gathers the answer, stops one
// that is too large while it comes, and follows only allowed redirects.
@interface FeedFetch : NSObject <NSURLSessionDataDelegate>
{
@public
    std::string keepTo; // see feed::redirectAllowed
    void (^answer)(const std::string &body, const std::string &why);
@private
    std::string body;
    std::string problem;
    int redirects;
}
@end

@implementation FeedFetch

- (void)URLSession:(NSURLSession *)session
                          task:(NSURLSessionTask *)task
    willPerformHTTPRedirection:(NSHTTPURLResponse *)response
                    newRequest:(NSURLRequest *)request
             completionHandler:(void (^)(NSURLRequest *))follow
{
    (void)session;
    const char *from = response.URL.absoluteString.UTF8String, *to = request.URL.absoluteString.UTF8String;
    if (++redirects > ww::feed::kMaxRedirects)
        problem = "too many redirects";
    else if (!from || !to || !ww::feed::redirectAllowed(keepTo, from, to))
        problem = "it was redirected to an address that is not allowed";
    follow(problem.empty() ? request : nil);
    if (!problem.empty())
        [task cancel];
}

- (void)URLSession:(NSURLSession *)session dataTask:(NSURLSessionDataTask *)task didReceiveData:(NSData *)data
{
    (void)session;
    if (!problem.empty())
        return;
    if (body.size() + data.length > (8u << 20)) { // as curl's --max-filesize
        problem = "the answer is too large";
        body.clear();
        [task cancel];
        return;
    }
    body.append(static_cast<const char *>(data.bytes), data.length);
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task didCompleteWithError:(NSError *)failure
{
    (void)session;
    if (problem.empty() && failure)
        problem = failure.localizedDescription.UTF8String;
    if (problem.empty() && [task.response isKindOfClass:NSHTTPURLResponse.class]) {
        const NSInteger status = static_cast<NSHTTPURLResponse *>(task.response).statusCode;
        if (status >= 400)
            problem = "HTTP " + std::to_string(status);
    }
    answer(problem.empty() ? body : std::string(), problem);
}

@end

// Follows one web cell: links that open a new window load in the cell,
// and a crashed page process counts as an exit (the supervisor restarts it).
// It also hears whether the page plays sound, and takes the speaker's click.
@interface WebCellDelegate : NSObject <WKNavigationDelegate, WKUIDelegate, WKScriptMessageHandler>
@property(nonatomic) int cellId;
- (void)soundPressed:(id)sender;
@end


@implementation WebCellDelegate

- (WKWebView *)webView:(WKWebView *)webView
    createWebViewWithConfiguration:(WKWebViewConfiguration *)configuration
               forNavigationAction:(WKNavigationAction *)action
                    windowFeatures:(WKWindowFeatures *)features
{
    (void)configuration;
    (void)features;
    [webView loadRequest:action.request]; // no pop-up windows on the wall
    return nil;
}

- (void)userContentController:(WKUserContentController *)controller didReceiveScriptMessage:(WKScriptMessage *)message
{
    (void)controller;
    WallCell *cell = findCell(self.cellId);
    if (!cell || cell->web != message.webView || ![message.body isKindOfClass:NSDictionary.class])
        return;
    NSDictionary *body = message.body;
    if ([message.name isEqualToString:@"wwVideo"]) { // the shape of the video filling the cell (0: none)
        NSNumber *shape = body[@"shape"];
        if (message.frameInfo.isMainFrame && [shape isKindOfClass:NSNumber.class])
            fitVideo(self.cellId, shape.doubleValue);
        return;
    }
    if ([message.name isEqualToString:@"wwPlace"]) { // where the page's video is now
        NSNumber *time = body[@"t"], *duration = body[@"d"];
        if ([time isKindOfClass:NSNumber.class] && [duration isKindOfClass:NSNumber.class] &&
            videoPlaces.remember(cell->webAddress, time.doubleValue, duration.doubleValue,
                                 static_cast<std::int64_t>(std::time(nullptr))))
            videoPlacesDirty = true;
        return;
    }
    NSString *frame = body[@"frame"];
    NSNumber *sound = body[@"sound"];
    if (![frame isKindOfClass:NSString.class] || ![sound isKindOfClass:NSNumber.class])
        return;
    const std::string key = frame.UTF8String ? frame.UTF8String : "";
    if (sound.boolValue && cell->soundFrames.size() >= 64 && !cell->soundFrames.count(key))
        return; // a page cannot make this grow without end
    const bool before = playsSound(*cell);
    if (sound.boolValue)
        cell->soundFrames[key] = true;
    else
        cell->soundFrames.erase(key);
    if (playsSound(*cell) != before)
        log("cell %d: %s", self.cellId, before ? "no sound any more" : "plays sound");
    showSound(*cell); // also gives a new frame the cell's mute
}

- (void)soundPressed:(id)sender
{
    (void)sender;
    audioFocus.toggle(self.cellId);
    if (audioFocus.heard())
        log("sound: cell %d is heard, every other cell is muted", audioFocus.heard());
    else
        log("sound: every cell is muted");
    showSoundEverywhere();
}

- (void)webViewWebContentProcessDidTerminate:(WKWebView *)webView
{
    log("cell %d: the page's web process ended", self.cellId);
    if (WallCell *cell = findCell(self.cellId); cell && cell->web == webView) {
        [webView removeFromSuperview];
        cell->web = nil;
        cell->webDelegate = nil;
        cell->webExited = true;
        cell->soundButton = nil;
        cell->soundFrames.clear();
        audioFocus.forget(self.cellId);
        videoFit.forget(self.cellId);
    }
}


- (void)webView:(WKWebView *)webView didFailProvisionalNavigation:(WKNavigation *)navigation withError:(NSError *)error
{
    (void)webView;
    (void)navigation;
    log("cell %d: page did not load: %s", self.cellId, error.localizedDescription.UTF8String);
}

@end

namespace {

// A video's fullscreen button fills the cell, never the screen. WebKit's own
// fullscreen takes the whole screen (and is off in a WKWebView), so the page
// gets a fullscreen of its own: the element is laid over the whole page,
// which is the cell, and the page is told it is fullscreen. Esc leaves it.
const char *const kFullscreenInCell = R"JS((() => {
  if (window.__wwFullscreen) return;
  window.__wwFullscreen = true;
  let current = null;
  const css = document.createElement('style');
  css.textContent = '[data-ww-fullscreen]{position:fixed!important;inset:0!important;width:100vw!important;' +
    'height:100vh!important;max-width:none!important;max-height:none!important;margin:0!important;' +
    'transform:none!important;z-index:2147483647!important;background:#000!important;object-fit:contain}' +
    // A player filling the cell: the video and what lies between them fill it too.
    '[data-ww-fill]{width:100%!important;height:100%!important;max-width:none!important;' +
    'max-height:none!important;transform:none!important}video[data-ww-fill]{object-fit:contain!important}' +
    // The rest of the page is hidden, so its menus and ads cannot cover it.
    'html[data-ww-fs] body *:not([data-ww-fullscreen]):not(:has([data-ww-fullscreen])):not([data-ww-fullscreen] *)' +
    '{visibility:hidden!important}';
  const fire = (target) => {
    for (const type of ['fullscreenchange', 'webkitfullscreenchange'])
      (target.isConnected ? target : document).dispatchEvent(new Event(type, {bubbles: true}));
  };
  const enter = (target) => {
    if (current !== target) {
      if (current) current.removeAttribute('data-ww-fullscreen');
      if (!css.isConnected) (document.head || document.documentElement).appendChild(css);
      current = target;
      target.setAttribute('data-ww-fullscreen', '');
      document.documentElement.setAttribute('data-ww-fs', '');
      fire(target);
    }
    return Promise.resolve();
  };
  const exit = () => {
    if (current) {
      const target = current;
      current = null;
      document.documentElement.removeAttribute('data-ww-fs');
      target.removeAttribute('data-ww-fullscreen');
      fire(target);
    }
    return Promise.resolve();
  };
  const el = Element.prototype, doc = Document.prototype, video = HTMLVideoElement.prototype;
  el.requestFullscreen = function () { return enter(this); };
  el.webkitRequestFullscreen = el.webkitRequestFullScreen = function () { enter(this); };
  doc.exitFullscreen = exit;
  doc.webkitExitFullscreen = doc.webkitCancelFullScreen = function () { exit(); };
  video.webkitEnterFullscreen = video.webkitEnterFullScreen = function () { enter(this); };
  video.webkitExitFullscreen = video.webkitExitFullScreen = function () { exit(); };
  const getter = (proto, name, get) => Object.defineProperty(proto, name, {configurable: true, get});
  for (const name of ['fullscreenElement', 'webkitFullscreenElement', 'webkitCurrentFullScreenElement'])
    getter(doc, name, () => current);
  for (const name of ['fullscreenEnabled', 'webkitFullscreenEnabled'])
    getter(doc, name, () => true);
  for (const name of ['fullscreen', 'webkitIsFullScreen'])
    getter(doc, name, () => current !== null);
  // With fullscreen off, WebKit has no onfullscreenchange either, and pages
  // that look for it (YouTube) never listen for the change: give them one.
  for (const proto of [doc, el])
    for (const type of ['fullscreenchange', 'fullscreenerror', 'webkitfullscreenchange', 'webkitfullscreenerror']) {
      const name = 'on' + type, handlers = new WeakMap();
      if (name in proto) continue;
      Object.defineProperty(proto, name, {configurable: true, enumerable: true,
        get() { return handlers.get(this) || null; },
        set(f) {
          const old = handlers.get(this);
          if (old) this.removeEventListener(type, old);
          if (typeof f === 'function') { handlers.set(this, f); this.addEventListener(type, f); } else handlers.delete(this);
        }});
    }
  getter(video, 'webkitSupportsFullscreen', () => true);
  getter(video, 'webkitDisplayingFullscreen', function () { return current === this; });
  document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && current) exit(); }, true);
})();)JS";

// --wonderwall-video-fullscreen: the page's video fills the cell as soon as
// it plays, in every frame of the page:
// - A cookie question is answered with its reject button, once (WebKit
//   remembers the answer); a live page that waits for its play button
//   (NRK's "Se direkte") gets it pressed, once.
// - A playing video wins over a paused one, then the biggest (not a
//   preview or an ad thumbnail).
// - A player in a frame (YouTube or Dailymotion inside a news site) fills
//   its frame, and the frame fills the cell.
// Leaving fullscreen (Esc or the player's own button) is respected until the
// page loads again.
const char *const kVideoFullscreen = R"JS((() => {
  if (window.__wwVideo) return;
  window.__wwVideo = true;
  const top = window.top === window;
  let entered = null, pressed = false, started = false, declined = false, done = false, ticks = 0;
  const play = /^(se direkte|direkte nå|spill av|play|watch live)(?![a-zæøå])/i;
  const reject = /^(reject|reject all|deny|decline|refuse|refuse all|avvis|avvis alle|avslå|continue without agreeing|only necessary|necessary only)[^a-zæøå]*$/i;
  const label = (b) => (b.getAttribute('aria-label') || b.innerText || '').replace(/\s+/g, ' ').trim();
  // Buttons, also inside shadow roots (some cookie questions live there).
  const buttons = (selector) => {
    const found = [];
    const walk = (root) => {
      found.push(...root.querySelectorAll(selector));
      for (const e of root.querySelectorAll('*')) if (e.shadowRoot) walk(e.shadowRoot);
    };
    walk(document);
    return found;
  };
  const shown = (e) => { const r = e.getBoundingClientRect(); return r.width > 0 && r.height > 0; };
  const up = (fill) => { if (!top) try { window.parent.postMessage({wwFill: fill}, '*'); } catch (e) {} };
  // The player around a video: the outermost element about the video's size.
  // Its controls lie over the video, so they come along into fullscreen (with
  // the video alone they were hidden, and a click reached no player). The
  // video and the elements in between are marked to fill it.
  let filled = [];
  const unfill = () => { for (const e of filled) e.removeAttribute('data-ww-fill'); filled = []; };
  const player = (v) => {
    const r = v.getBoundingClientRect(), near = (a, b) => Math.abs(a - b) <= 8;
    const chain = [v];
    for (let e = v.parentElement; e && e !== document.body && e !== document.documentElement; e = e.parentElement) {
      const p = e.getBoundingClientRect();
      if (!near(p.left, r.left) || !near(p.top, r.top) || !near(p.width, r.width) || !near(p.height, r.height)) break;
      chain.push(e);
    }
    const outer = chain.pop();
    unfill();
    for (const e of chain) e.setAttribute('data-ww-fill', '');
    filled = chain;
    return outer;
  };
  window.addEventListener('message', (e) => { // a frame inside this one has its video in fullscreen
    if (!e.data || typeof e.data.wwFill !== 'boolean') return;
    const frame = [...document.querySelectorAll('iframe')].find((f) => f.contentWindow === e.source);
    if (!frame) return;
    if (e.data.wwFill && !done && !document.fullscreenElement) {
      frame.requestFullscreen();
      entered = frame;
      up(true);
    } else if (!e.data.wwFill && document.fullscreenElement === frame) {
      document.exitFullscreen();
    }
  });
  const timer = setInterval(() => {
    ++ticks;
    if (!declined && ticks <= 30) {
      const button = buttons('button, [role=button], a').find((b) => reject.test(label(b)) && shown(b));
      if (button) {
        declined = true;
        button.click();
        return;
      }
    }
    if (entered && (!entered.isConnected || (filled.length && !filled[0].isConnected))) {
      // The page replaced the player or its video (an ad ended): find it again.
      document.exitFullscreen();
      entered = null;
      unfill();
    }
    if (entered) {
      if (document.fullscreenElement !== entered) { done = true; clearInterval(timer); unfill(); up(false); }
      return;
    }
    if (done || document.fullscreenElement) return;
    // A playing video before a paused one, then the biggest.
    let video = null, best = -1;
    for (const v of document.querySelectorAll('video')) {
      const r = v.getBoundingClientRect(), area = r.width * r.height;
      const score = area < 40 * 30 ? -1 : area + (v.paused ? 0 : 1e9);
      if (v.readyState > 0 && score > best) { video = v; best = score; }
    }
    if (video && best >= 0) {
      entered = player(video);
      entered.requestFullscreen();
      up(true);
      return;
    }
    const button = pressed ? null : buttons('button').find((b) => play.test(label(b)) && shown(b));
    if (button) {
      pressed = true;
      button.click();
    } else if (!started && ticks > 5) { // no button started it: start the biggest video
      let still = null, most = 0;
      for (const v of document.querySelectorAll('video')) {
        const r = v.getBoundingClientRect();
        if (r.width * r.height > most) { still = v; most = r.width * r.height; }
      }
      if (still) { started = true; still.play().catch(() => {}); }
    }
  }, 1000);
})();)JS";

// Sound in a web cell, in every frame of the page. Video and audio stay
// muted until WonderWall lets the cell be heard: the page may mute and unmute
// as it likes (its player shows what it asked for), but while the cell is
// muted nothing is heard. Each frame tells WonderWall whether it plays sound
// (a playing video or audio with an audio track); the cell's speaker shows
// then. __wwSetMuted(m) is called in the main frame and passed to the frames
// inside it.
const char *const kSoundInCell = R"JS((() => {
  if (window.__wwSound) return;
  window.__wwSound = true;
  let muted = true, last = null;
  const frame = Math.random().toString(36).slice(2);
  const wished = new WeakMap();
  const proto = HTMLMediaElement.prototype;
  const own = Object.getOwnPropertyDescriptor(proto, 'muted');
  const apply = (media) => own.set.call(media, muted || (wished.get(media) ?? false));
  Object.defineProperty(proto, 'muted', {configurable: true, enumerable: true,
    get() { return wished.has(this) ? wished.get(this) : own.get.call(this); },
    set(value) { wished.set(this, !!value); apply(this); }});
  for (const type of ['loadstart', 'play', 'playing'])
    document.addEventListener(type, (e) => { if (e.target instanceof HTMLMediaElement) apply(e.target); }, true);
  const media = () => document.querySelectorAll('video, audio');
  const tell = (sound) => {
    if (sound === last) return;
    last = sound;
    try { window.webkit.messageHandlers.wwAudio.postMessage({frame, sound}); } catch (e) {}
  };
  setInterval(() => tell([...media()].some((m) => !m.paused && !m.ended && m.readyState > 2 &&
                                                  (!m.audioTracks || m.audioTracks.length > 0))), 1000);
  window.addEventListener('pagehide', () => tell(false));
  const set = (m) => {
    muted = m;
    media().forEach(apply);
    for (let i = 0; i < window.frames.length; i++)
      try { window.frames[i].postMessage({wwMuted: m}, '*'); } catch (e) {}
  };
  window.addEventListener('message', (e) => {
    if (e.source === window.parent && e.data && typeof e.data.wwMuted === 'boolean') set(e.data.wwMuted);
  });
  if (window.top === window) window.__wwSetMuted = set;
})();)JS";

// Measures the video that fills the cell: a playing video covering most of
// its page, or a frame that does while a video covers most of that frame
// (frames tell their parent; the main frame tells WonderWall). Its shape
// (width / height) goes to "wwVideo" every two seconds, and 0 once when
// there is none any more; the wall fits the cell to it if it is a little off.
const char *const kVideoShape = R"JS((() => {
  if (window.__wwShape) return;
  window.__wwShape = true;
  const top = window.top === window;
  const frames = new Map(); // a child frame's window -> the shape it reports
  const fills = (r) => r.width >= innerWidth * 0.8 && r.height >= innerHeight * 0.8;
  const shape = () => {
    for (const v of document.querySelectorAll('video'))
      if (!v.paused && !v.ended && v.readyState > 1 && v.videoWidth > 0 && v.videoHeight > 0 &&
          fills(v.getBoundingClientRect()))
        return v.videoWidth / v.videoHeight;
    for (const f of document.querySelectorAll('iframe')) {
      const s = frames.get(f.contentWindow);
      if (s > 0 && fills(f.getBoundingClientRect())) return s;
    }
    return 0;
  };
  window.addEventListener('message', (e) => {
    if (e.source && e.data && typeof e.data.wwShape === 'number') frames.set(e.source, e.data.wwShape);
  });
  let last = 0;
  setInterval(() => {
    const s = shape();
    if (!top) { try { window.parent.postMessage({wwShape: s}, '*'); } catch (e) {} return; }
    if (s === 0 && last === 0) return;
    last = s;
    try { window.webkit.messageHandlers.wwVideo.postMessage({shape: s}); } catch (e) {}
  }, 2000);
})();)JS";

// Where the page's video is, in every frame: the biggest video with a length
// (a live stream has none; a short one is an ad) goes to "wwPlace" every two
// seconds and when it is paused or moved. window.__wwResumeAt ({t, d}, set
// before the page when WonderWall knows where this source's video was)
// moves the video of that length there once it can, and checks for ten
// seconds that the player keeps it there; until then nothing is told, so a
// page that starts from the beginning does not overwrite the place.
const char *const kVideoPlace = R"JS((() => {
  if (window.__wwPlace) return;
  window.__wwPlace = true;
  const want = window.__wwResumeAt;
  let waiting = !!(want && want.t > 0 && want.d > 0);
  let last = -1;
  const pick = () => {
    let best = null, most = -1;
    for (const v of document.querySelectorAll('video')) {
      if (!isFinite(v.duration) || v.duration < 120 || v.readyState < 1) continue;
      const r = v.getBoundingClientRect(), area = r.width * r.height;
      if (area > most) { best = v; most = area; }
    }
    return best;
  };
  const tell = () => {
    if (waiting) return;
    const v = pick();
    if (!v || Math.abs(v.currentTime - last) < 0.5) return;
    last = v.currentTime;
    try { window.webkit.messageHandlers.wwPlace.postMessage({t: v.currentTime, d: v.duration}); } catch (e) {}
  };
  setInterval(tell, 2000);
  for (const type of ['pause', 'seeked']) document.addEventListener(type, () => setTimeout(tell, 0), true);
  if (!waiting) return;
  let ticks = 0, seeks = 0, held = 0, target = null;
  const seek = setInterval(() => {
    const stop = () => { clearInterval(seek); waiting = false; };
    if (++ticks > 240) return stop(); // two minutes: not this page's video
    if (!target)
      for (const v of document.querySelectorAll('video'))
        if (isFinite(v.duration) && Math.abs(v.duration - want.d) < 3 && v.readyState >= 1) { target = v; break; }
    if (!target) return;
    if (target.currentTime < want.t - 3) {
      if (seeks++ >= 3) return stop(); // the player will not have it
      target.currentTime = want.t;
      held = ticks;
    } else if (ticks - held >= 20) {
      stop();
    }
  }, 500);
})();)JS";

// The speaker in a web cell's top left corner (players keep their controls
// at the bottom). It shows while the page
// plays sound, or while the cell is the one heard: crossed out when muted.
// A click lets the cell be heard (and mutes the others), or mutes it again.
NSButton *makeSoundButton(WKWebView *web, id target)
{
    const CGFloat size = 40, margin = 12;
    NSButton *button = [NSButton buttonWithImage:[[NSImage alloc] init] target:target action:@selector(soundPressed:)];
    button.bordered = NO;
    button.wantsLayer = YES;
    button.layer.backgroundColor = [NSColor colorWithWhite:0 alpha:0.6].CGColor;
    button.layer.cornerRadius = size / 2;
    button.contentTintColor = NSColor.whiteColor;
    button.imageScaling = NSImageScaleProportionallyDown;
    const NSRect bounds = web.bounds;
    button.frame = NSMakeRect(margin, web.isFlipped ? margin : bounds.size.height - size - margin, size, size);
    button.autoresizingMask = NSViewMaxXMargin | (web.isFlipped ? NSViewMaxYMargin : NSViewMinYMargin);
    button.hidden = YES;
    [web addSubview:button positioned:NSWindowAbove relativeTo:nil];
    return button;
}

void showSound(WallCell &cell)
{
    if (!cell.web)
        return;
    const bool muted = audioFocus.muted(cell.id);
    if (NSButton *button = cell.soundButton) {
        NSImage *image = [NSImage imageWithSystemSymbolName:muted ? @"speaker.slash.fill" : @"speaker.wave.2.fill"
                                   accessibilityDescription:muted ? @"Muted: click to hear this cell" : @"Heard: click to mute"];
        button.image = [image imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:17
                                                                                                         weight:NSFontWeightSemibold]];
        button.toolTip = muted ? @"Click to hear this cell (the others are muted)" : @"Click to mute";
        button.hidden = muted && !playsSound(cell);
    }
    [cell.web evaluateJavaScript:muted ? @"window.__wwSetMuted && window.__wwSetMuted(true)"
                                       : @"window.__wwSetMuted && window.__wwSetMuted(false)"
               completionHandler:nil];
}

void showSoundEverywhere()
{
    for (auto &cell : cells)
        showSound(cell);
}

// A closed web view (an applet without "network": true): every http(s) and
// ws(s) load is blocked, except to the hosts its options name ("network":
// "options"). Each set of rules is compiled once, the first time.
NSMutableDictionary<NSString *, WKContentRuleList *> *closedRules = nil;

void loadClosed(WKWebView *web, const std::vector<std::string> &hosts, void (^load)(void))
{
    NSString *rules = @(ww::webKitNetworkRules(hosts).c_str());
    if (!closedRules)
        closedRules = [NSMutableDictionary dictionary];
    if (WKContentRuleList *known = closedRules[rules]) {
        [web.configuration.userContentController addContentRuleList:known];
        load();
        return;
    }
    NSString *identifier =
        hosts.empty() ? @"WonderWallOffline"
                      : [@"WonderWallHosts-" stringByAppendingString:@(ww::sha256Hex(rules.UTF8String).substr(0, 16).c_str())];
    [WKContentRuleListStore.defaultStore
        compileContentRuleListForIdentifier:identifier
                     encodedContentRuleList:rules
                          completionHandler:^(WKContentRuleList *list, NSError *problem) {
                              if (list) {
                                  closedRules[rules] = list;
                                  [web.configuration.userContentController addContentRuleList:list];
                                  load();
                              } else {
                                  log("applet: no network rules (%s); not loaded",
                                      problem.localizedDescription.UTF8String);
                              }
                          }];
}

bool PosixBackend::startWeb(WallCell &cell, const std::string &url, bool videoFullscreen, const ww::BrowserNetwork &network,
                            std::string *error)
{
    NSURL *address = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]];
    if (!address || !address.scheme) {
        *error = "not a web address: " + url;
        return false;
    }
    if (!wallHost) {
        *error = "the wall is not ready";
        return false;
    }
    WKWebViewConfiguration *config = [[WKWebViewConfiguration alloc] init];
    config.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone; // video plays by itself
    [config.userContentController
        addUserScript:[[WKUserScript alloc] initWithSource:@(kFullscreenInCell)
                                             injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                          forMainFrameOnly:NO]];
    if (videoFullscreen)
        [config.userContentController
            addUserScript:[[WKUserScript alloc] initWithSource:@(kVideoFullscreen)
                                                 injectionTime:WKUserScriptInjectionTimeAtDocumentEnd
                                              forMainFrameOnly:NO]];
    [config.userContentController
        addUserScript:[[WKUserScript alloc] initWithSource:@(kSoundInCell)
                                             injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                          forMainFrameOnly:NO]];
    WebCellDelegate *delegate = [[WebCellDelegate alloc] init];
    delegate.cellId = cell.id;
    [config.userContentController
        addUserScript:[[WKUserScript alloc] initWithSource:@(kVideoShape)
                                             injectionTime:WKUserScriptInjectionTimeAtDocumentEnd
                                          forMainFrameOnly:NO]];
    [config.userContentController addScriptMessageHandler:delegate name:@"wwAudio"];
    [config.userContentController addScriptMessageHandler:delegate name:@"wwVideo"];
    if (const auto place = videoPlaces.placeFor(url)) { // the video goes on where it was
        [config.userContentController
            addUserScript:[[WKUserScript alloc]
                                initWithSource:[NSString stringWithFormat:@"window.__wwResumeAt={t:%.1f,d:%.1f};",
                                                                          place->time, place->duration]
                                 injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                              forMainFrameOnly:NO]];
        log("cell %d: its video goes on at %d:%02d", cell.id, static_cast<int>(place->time) / 60,
            static_cast<int>(place->time) % 60);
    }
    [config.userContentController
        addUserScript:[[WKUserScript alloc] initWithSource:@(kVideoPlace)
                                             injectionTime:WKUserScriptInjectionTimeAtDocumentEnd
                                          forMainFrameOnly:NO]];
    [config.userContentController addScriptMessageHandler:delegate name:@"wwPlace"];
    const ww::Rect r = profile.layout.cellRect(
        cell.id, {0, 0, static_cast<int>(wallHost.bounds.size.width), static_cast<int>(wallHost.bounds.size.height)});
    WKWebView *web = [[WKWebView alloc] initWithFrame:NSMakeRect(r.x, r.y, r.width, r.height) configuration:config];
    web.navigationDelegate = delegate;
    web.UIDelegate = delegate;
    web.allowsBackForwardNavigationGestures = YES;
    [wallHost addSubview:web];
    void (^load)(void) = ^{
        if (address.isFileURL) // an applet's copy: it may read its own folder
            [web loadFileURL:address allowingReadAccessToURL:[address URLByDeletingLastPathComponent]];
        else
            [web loadRequest:[NSURLRequest requestWithURL:address]];
    };
    if (network.closed)
        loadClosed(web, network.hosts, load);
    else
        load();
    cell.web = web;
    cell.webDelegate = delegate;
    cell.webAddress = url;
    cell.webExited = false;
    cell.pid = 0;
    cell.placed = true;
    cell.soundFrames.clear();
    cell.soundButton = makeSoundButton(web, delegate);
    audioFocus.forget(cell.id); // a page that starts is muted
    showSound(cell);
    log("cell %d: showing %s%s", cell.id, url.c_str(), videoFullscreen ? " (video fills the cell)" : "");
    return true;
}

PosixBackend backend;
std::unique_ptr<ww::Supervisor> supervisor;

void reapChildren()
{
    for (auto &cell : cells) {
        if (cell.builtinExited) {
            cell.builtinExited = false;
            log("cell %d: clock stopped", cell.id);
            supervisor->onExited(cell.id, Clock::now());
        }
        if (cell.webExited) {
            cell.webExited = false;
            log("cell %d: web page closed", cell.id);
            supervisor->onExited(cell.id, Clock::now());
        }
    }
    // Apps started through Launch Services are not our children: watch them.
    for (auto &cell : cells) {
        if (cell.app && cell.app.terminated) {
            log("cell %d: app %d exited", cell.id, cell.pid);
            cell.app = nil;
            cell.pid = 0;
            supervisor->onExited(cell.id, Clock::now());
        }
    }
    int status = 0;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        for (auto &cell : cells) {
            if (cell.pid != pid)
                continue;
            kill(-cell.pid, SIGKILL); // take the rest of the group with it
            log("cell %d: process %d exited", cell.id, pid);
            cell.pid = 0;
            supervisor->onExited(cell.id, Clock::now());
        }
    }
}

// The ticker's clock: seconds since WonderWall started (steady).
double wallSeconds()
{
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// Globe cells: read pins.json again when it has changed, and show the pins.
void readPins()
{
    ww::NativeFileSystem fs;
    for (auto &cell : cells) {
        if (!cell.globe)
            continue;
        const std::string line = cell.globe->refresh(fs, wallSeconds());
        if (line.empty())
            continue;
        log("cell %d: %s", cell.id, line.c_str());
        [wallHost setNeedsDisplay:YES];
    }
}

// Fetch what `fetcher` (a news cell's feeds, Admin View's stream test) asks
// for now. file:// addresses are read directly (a local feed works offline);
// the rest go through NSURLSession and are delivered on the main thread, if
// the fetcher is still there; then `done` (redraw) runs. `who` starts its
// lines in the log ("cell 3: ").
void fetchFor(const std::shared_ptr<ww::feed::Fetcher> &fetcher, const std::string &who, void (^done)(void))
{
    if (!fetcher)
        return;
    const double now = wallSeconds();
    const std::weak_ptr<ww::feed::Fetcher> weak = fetcher;
    for (const std::string &url : fetcher->due(now)) {
        if (const std::string path = ww::feed::filePathOf(url); !path.empty()) {
            ww::NativeFileSystem fs;
            std::string body, error;
            const bool ok = fs.read(path, &body, &error);
            fetcher->deliver(url, ok, body, error, now);
            log("%s%s %s: %s", who.c_str(), fetcher->what(), url.c_str(), ok ? "read" : error.c_str());
            done();
            continue;
        }
        NSURL *address = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]];
        NSString *scheme = address.scheme.lowercaseString;
        if (!address || !([scheme isEqualToString:@"https"] || [scheme isEqualToString:@"http"])) {
            fetcher->deliver(url, false, "", "not a web address", now);
            done();
            continue;
        }
        NSURLRequest *request = [NSURLRequest requestWithURL:address
                                                 cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                             timeoutInterval:20];
        const std::string fetchUrl = url, label = who; // blocks capture references as references: copy them
        FeedFetch *fetch = [[FeedFetch alloc] init];
        fetch->keepTo = fetcher->keepTo(url);
        fetch->answer = ^(const std::string &body, const std::string &why) {
            if (const auto source = weak.lock()) {
                source->deliver(fetchUrl, why.empty(), body, why, wallSeconds());
                log("%s%s %s: %s", label.c_str(), source->what(), fetchUrl.c_str(), why.empty() ? "fetched" : why.c_str());
                done();
            }
        };
        // Its own session: no cookies or cache, one time limit for all of it,
        // and the delegate decides on redirects and size, on the main thread.
        NSURLSessionConfiguration *config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        config.timeoutIntervalForResource = ww::feed::kFetchSeconds;
        NSURLSession *session = [NSURLSession sessionWithConfiguration:config
                                                              delegate:fetch
                                                         delegateQueue:[NSOperationQueue mainQueue]];
        NSURLSessionDataTask *task = [session dataTaskWithRequest:request];
        [task resume];
        [session finishTasksAndInvalidate]; // it lets go of the delegate when the task is done
    }
}

// News cells: fetch every feed that is due.
void fetchFeeds()
{
    for (auto &cell : cells)
        if (cell.ticker)
            fetchFor(cell.ticker, "cell " + std::to_string(cell.id) + ": ", ^{
                [wallHost setNeedsDisplay:YES];
            });
}

// Keep every window of each running app in its cell. Needs the
// Accessibility permission (System Settings > Privacy & Security). Runs on
// every tick: a window that is moved, resized or minimised goes back, and
// extra windows the app opens land in its cell too.
bool sameValue(AXUIElementRef window, CFStringRef attribute, AXValueType type, void *wanted)
{
    CFTypeRef value = nullptr;
    if (AXUIElementCopyAttributeValue(window, attribute, &value) != kAXErrorSuccess || !value)
        return false;
    bool same = false;
    if (type == static_cast<AXValueType>(kAXValueCGPointType)) {
        CGPoint have{};
        AXValueGetValue(static_cast<AXValueRef>(value), type, &have);
        const CGPoint *want = static_cast<CGPoint *>(wanted);
        same = std::fabs(have.x - want->x) < 1 && std::fabs(have.y - want->y) < 1;
    } else {
        CGSize have{};
        AXValueGetValue(static_cast<AXValueRef>(value), type, &have);
        const CGSize *want = static_cast<CGSize *>(wanted);
        same = std::fabs(have.width - want->width) < 1 && std::fabs(have.height - want->height) < 1;
    }
    CFRelease(value);
    return same;
}

void placeWindows()
{
    if (!AXIsProcessTrusted())
        return;
    const ww::Rect area = screenArea();
    for (auto &cell : cells) {
        if (cell.pid <= 0)
            continue;
        AXUIElementRef app = AXUIElementCreateApplication(cell.pid);
        CFArrayRef windows = nullptr;
        if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, reinterpret_cast<CFTypeRef *>(&windows)) ==
                kAXErrorSuccess && windows) {
            const ww::Rect r = profile.layout.cellRect(cell.id, area);
            CGPoint position = CGPointMake(r.x, r.y);
            CGSize size = CGSizeMake(r.width, r.height);
            for (CFIndex i = 0; i < CFArrayGetCount(windows); ++i) {
                auto window = static_cast<AXUIElementRef>(const_cast<void *>(CFArrayGetValueAtIndex(windows, i)));
                CFTypeRef subrole = nullptr;
                const bool standard =
                    AXUIElementCopyAttributeValue(window, kAXSubroleAttribute, &subrole) == kAXErrorSuccess &&
                    subrole && CFEqual(subrole, kAXStandardWindowSubrole);
                if (subrole)
                    CFRelease(subrole);
                if (!standard)
                    continue; // dialogs, menus and popups stay where the app puts them
                CFTypeRef minimized = nullptr;
                if (AXUIElementCopyAttributeValue(window, kAXMinimizedAttribute, &minimized) == kAXErrorSuccess &&
                    minimized) {
                    if (CFBooleanGetValue(static_cast<CFBooleanRef>(minimized)))
                        AXUIElementSetAttributeValue(window, kAXMinimizedAttribute, kCFBooleanFalse);
                    CFRelease(minimized);
                }
                const auto pointType = static_cast<AXValueType>(kAXValueCGPointType);
                const auto sizeType = static_cast<AXValueType>(kAXValueCGSizeType);
                if (!sameValue(window, kAXSizeAttribute, sizeType, &size)) {
                    AXValueRef v = AXValueCreate(sizeType, &size);
                    AXUIElementSetAttributeValue(window, kAXSizeAttribute, v);
                    CFRelease(v);
                }
                if (!sameValue(window, kAXPositionAttribute, pointType, &position)) {
                    AXValueRef v = AXValueCreate(pointType, &position);
                    AXUIElementSetAttributeValue(window, kAXPositionAttribute, v);
                    CFRelease(v);
                }
                if (!cell.placed)
                    log("cell %d: window placed at %d,%d %dx%d", cell.id, r.x, r.y, r.width, r.height);
                cell.placed = true;
            }
        }
        if (windows)
            CFRelease(windows);
        CFRelease(app);
    }
}

// ---- profile and settings ------------------------------------------------

// Notices `wonderwall config ...` (or an editor) changing the files.
ww::ChangeWatch fileWatch;
ww::ChangeWatch logoWatch;
int watchTicks = 0;

void loadEverything()
{
    ww::NativeFileSystem fs;
    fileWatch.setPaths({profilePath, settingsPath});
    logoWatch.setPaths({logoPath()}); // a new logo is shown without restarting the apps
    wallLogo = [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:logoPath().c_str()]];
    fileWatch.reset(fs);
    logoWatch.reset(fs);
    ww::LoadedProfile loaded = ww::loadProfile(fs, profilePath);
    profile = std::move(loaded.profile);
    videoFit.reset(); // a profile as saved: nothing fitted yet
    layoutBeforeFit.reset();
    profileSource = loaded.source;
    profileProblem.clear();
    for (const auto &problem : loaded.problems)
        log("profile: %s", problem.c_str());
    if (loaded.needsAdmin())
        profileProblem = loaded.problems.empty() ? std::string() : loaded.problems.front();

    const ww::LoadedSettings settings = ww::loadSettings(fs, settingsPath);
    if (!settings.problem.empty()) {
        log("settings: %s (failing closed)", settings.problem.c_str());
        settingsLine = "settings broken error=\"" + ww::quoteFree(settings.problem) + "\"";
    } else if (settings.found) {
        settingsLine = "settings ok apps=" + std::to_string(settings.settings.apps.size()) +
                       (settings.settings.allowCustomCommands ? " custom=allowed" : " custom=denied");
    }
    loadedSettings = settings.settings;
    {
        ww::NativeFileSystem appsFs;
        ww::resolveApps(&profile, settings.settings, &appsFs, appletsFolder(),
                        static_cast<int>(NSScreen.mainScreen.frame.size.height));
        ww::ui::setWallTypography(
            ww::ui::typographyFor(profile.textSize, static_cast<int>(NSScreen.mainScreen.frame.size.height)), macMeasure);
    }
    for (const auto &warning : ww::lintProfile(profile))
        log("warning: %s", warning.c_str());
}

// One Cell per layout cell, and a supervisor for the profile's apps.
void buildCells()
{
    cells.clear();
    for (const auto &layoutCell : profile.layout.cells()) {
        WallCell cell;
        cell.id = layoutCell.id;
        cells.push_back(cell);
    }
    supervisor = std::make_unique<ww::Supervisor>(profile, backend);
}

std::string cellState(int id)
{
    const ww::CellStatus *status = supervisor ? supervisor->find(id) : nullptr;
    if (!status)
        return std::string();
    std::string text = ww::stateName(status->state);
    if (status->state != ww::CellState::Running && !status->lastError.empty())
        text += ": " + status->lastError;
    return text;
}

// WonderWall owns the screen: hide every other app, so only the wall and
// the cell apps are visible (on Linux and Windows nothing else runs at all).
// Cmd+Tab still brings an app back; clicking the wall hides them again.
void showOnlyWall()
{
    if (keepOtherApps || selfTest)
        return;
    const pid_t self = getpid();
    for (NSRunningApplication *app in [NSWorkspace sharedWorkspace].runningApplications) {
        if (app.activationPolicy != NSApplicationActivationPolicyRegular || app.processIdentifier == self)
            continue;
        bool cellApp = false;
        for (const auto &cell : cells)
            cellApp = cellApp || (cell.pid > 0 && cell.pid == app.processIdentifier);
        if (cellApp)
            [app unhide];
        else if (!app.hidden)
            [app hide];
    }
}

} // namespace

static NSColor *toNSColor(ww::ui::Color c)
{
    return [NSColor colorWithSRGBRed:c.r / 255.0 green:c.g / 255.0 blue:c.b / 255.0 alpha:1.0];
}

// Big text (DrawCommand::size): the monospaced system font, made once per size.
static NSFont *fontForSize(int size)
{
    static std::map<int, NSFont *> fonts;
    if (const auto it = fonts.find(size); it != fonts.end())
        return it->second;
    NSFont *font = [NSFont monospacedSystemFontOfSize:std::max(6.0, size * 0.8) weight:NSFontWeightRegular];
    fonts[size] = font;
    return font;
}

// What the core lays big text out with: the real size of that font.
static ww::ui::FontMetrics macMeasure(int size)
{
    static std::map<int, ww::ui::FontMetrics> cache;
    if (const auto it = cache.find(size); it != cache.end())
        return it->second;
    NSFont *font = fontForSize(size);
    ww::ui::FontMetrics m;
    m.charWidth = static_cast<int>(std::ceil([@"M" sizeWithAttributes:@{NSFontAttributeName : font}].width));
    m.lineHeight = static_cast<int>(std::ceil(font.ascender - font.descender + font.leading));
    return cache[size] = m;
}

// Paints a core DisplayList into the current (flipped) view.
static void paint(const ww::ui::DisplayList &list, NSFont *font)
{
    bool clipped = false;
    for (const auto &cmd : list.commands()) {
        const NSRect r = NSMakeRect(cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height);
        switch (cmd.kind) {
        case ww::ui::DrawCommand::Kind::Clip:
            if (clipped)
                [NSGraphicsContext restoreGraphicsState];
            clipped = cmd.rect.width > 0 && cmd.rect.height > 0;
            if (clipped) {
                [NSGraphicsContext saveGraphicsState];
                NSRectClip(r);
            }
            break;
        case ww::ui::DrawCommand::Kind::Fill:
            [toNSColor(cmd.color) setFill];
            NSRectFill(r);
            break;
        case ww::ui::DrawCommand::Kind::Frame:
            [toNSColor(cmd.color) setFill];
            NSFrameRectWithWidth(r, cmd.thickness);
            break;
        case ww::ui::DrawCommand::Kind::Text: {
            NSString *text = [NSString stringWithUTF8String:cmd.text.c_str()];
            if (!text)
                break;
            NSDictionary *attrs = @{NSFontAttributeName : cmd.size > 0 ? fontForSize(cmd.size) : font,
                                    NSForegroundColorAttributeName : toNSColor(cmd.color)};
            [text drawAtPoint:NSMakePoint(cmd.rect.x, cmd.rect.y + 1) withAttributes:attrs];
            break;
        }
        case ww::ui::DrawCommand::Kind::Lines:
        case ww::ui::DrawCommand::Kind::Shape: {
            NSBezierPath *path = [NSBezierPath bezierPath];
            [path moveToPoint:NSMakePoint(cmd.points[0].x, cmd.points[0].y)];
            for (std::size_t i = 1; i < cmd.points.size(); ++i)
                [path lineToPoint:NSMakePoint(cmd.points[i].x, cmd.points[i].y)];
            if (cmd.kind == ww::ui::DrawCommand::Kind::Shape) {
                [path closePath];
                [toNSColor(cmd.color) setFill];
                [path fill];
            } else {
                path.lineWidth = cmd.thickness;
                path.lineJoinStyle = NSLineJoinStyleRound;
                path.lineCapStyle = NSLineCapStyleRound;
                [toNSColor(cmd.color) setStroke];
                [path stroke];
            }
            break;
        }
        case ww::ui::DrawCommand::Kind::Picture: { // a news feed's logo
            const int w = cmd.rect.width, h = cmd.rect.height;
            NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                            pixelsWide:w
                                                                            pixelsHigh:h
                                                                         bitsPerSample:8
                                                                       samplesPerPixel:4
                                                                              hasAlpha:YES
                                                                              isPlanar:NO
                                                                        colorSpaceName:NSDeviceRGBColorSpace
                                                                           bytesPerRow:w * 4
                                                                          bitsPerPixel:32];
            unsigned char *dst = rep.bitmapData;
            const std::vector<std::uint8_t> &src = *cmd.picture;
            for (std::size_t i = 0; dst && i + 3 < src.size(); i += 4) { // B,G,R,X -> R,G,B,A
                dst[i] = src[i + 2];
                dst[i + 1] = src[i + 1];
                dst[i + 2] = src[i];
                dst[i + 3] = 255;
            }
            [rep drawInRect:r
                   fromRect:NSZeroRect
                  operation:NSCompositingOperationSourceOver
                   fraction:1
             respectFlipped:YES
                      hints:nil];
            break;
        }
        }
    }
    if (clipped)
        [NSGraphicsContext restoreGraphicsState];
}

// ---- wall backdrop ---------------------------------------------------------
// WonderWall's own surface: covers the usable screen just above the desktop,
// so every app window sits on top of it, held in its cell. Empty, starting
// and failed cells show their name and state here.

// Borderless windows cannot take the keyboard by default; the wall must,
// so text fields in web cells can be typed into.
@interface WallWindow : NSWindow
@end

@implementation WallWindow

- (BOOL)canBecomeKeyWindow
{
    return YES;
}

@end

@interface WallView : NSView
@property(nonatomic, strong) NSFont *font;
@property(nonatomic, strong) NSFont *bigFont;
- (void)redrawCell:(const ww::Rect &)r;
- (void)redrawIfChanged;
@end

@implementation WallView {
    ww::ui::DisplayList shown_; // the cells without a built-in tool, as last drawn (see redrawIfChanged)
}

- (BOOL)isFlipped
{
    return YES;
}

- (void)mouseDown:(NSEvent *)event
{
    (void)event;
    showOnlyWall();
}

- (void)redrawCell:(const ww::Rect &)r
{
    [self setNeedsDisplayInRect:NSMakeRect(r.x, r.y, r.width, r.height)];
}

// The built-in tools say themselves when they move, and what starts, stops
// or loads them asks for a redraw. What is left is the state of the other
// cells ("starting", "failed: ..."): drawn again when it reads differently.
- (void)redrawIfChanged
{
    ww::ui::DisplayList now;
    [self list:&now builtins:NO];
    if (now == shown_)
        return;
    shown_ = std::move(now);
    [self setNeedsDisplay:YES];
}

// The wall as a display list. With `builtins`, what is being drawn now:
// cells outside it are left out. Without, all but the built-in tools.
- (void)list:(ww::ui::DisplayList *)out builtins:(BOOL)builtins
{
    ww::ui::DisplayList &list = *out;
    namespace c = ww::ui::colors;
    const ww::Rect area{0, 0, static_cast<int>(self.bounds.size.width), static_cast<int>(self.bounds.size.height)};
    list.fill(area, profile.layout.borders() ? c::divider : c::background); // the gaps are the borders
    const auto rects = profile.layout.cellRects(area);
    if (profile.layout.borders())
        for (const ww::Rect &r : rects)
            list.fill(r, c::background);
    const auto &layoutCells = profile.layout.cells();
    const int line = static_cast<int>(std::ceil(self.font.ascender - self.font.descender)) + 4;
    for (std::size_t i = 0; i < layoutCells.size(); ++i) {
        const ww::Rect r = rects[i];
        const int id = layoutCells[i].id;
        if (builtins && ![self needsToDrawRect:NSMakeRect(r.x, r.y, r.width, r.height)])
            continue;
        const ww::AppSpec *app = profile.appForCell(id);
        const std::string state = cellState(id);
        const std::string word = state.substr(0, state.find(':'));
        if (const WallCell *wc = findCell(id); wc && wc->showsBuiltin()) {
            if (!builtins)
                continue;
            ww::ui::FontMetrics metrics;
            metrics.charWidth = static_cast<int>(std::ceil([@"M" sizeWithAttributes:@{NSFontAttributeName : self.font}].width));
            metrics.lineHeight = line;
            ww::ui::renderBuiltin(&list, r, *wc, wallSeconds(), metrics, macMeasure);
            continue;
        }
        if (!app && wallLogo)
            continue; // only the logo, drawn below
        list.fill({r.x + 2, r.y + 2, r.width - 4, r.height - 4}, app ? c::cell : c::cellEmpty);
        const ww::ui::Color edge = word == "running" ? c::running
                                   : (word == "failed" || word == "waiting") ? c::problem
                                                                             : c::divider;
        list.frame({r.x + 2, r.y + 2, r.width - 4, r.height - 4}, edge, 1);
        const int x = r.x + 16;
        int y = r.y + 14;
        const std::string name = !app ? "(no app)" : !app->name.empty() ? app->name : app->appId;
        list.text(x, y, c::text, "Cell " + std::to_string(id) + "  " + name);
        y += line;
        if (!state.empty() && state != "empty")
            list.text(x, y, word == "running" ? c::textDim : edge, word == "running" ? "running - waiting for its window" : state);
        if (!app)
            list.text(x, y, c::textDim, "Cmd+, opens Admin View to choose an app");
    }
}

- (void)drawRect:(NSRect)dirty
{
    (void)dirty; // the box around what is drawn: needsToDrawRect knows the parts
    const ww::Rect area{0, 0, static_cast<int>(self.bounds.size.width), static_cast<int>(self.bounds.size.height)};
    const auto rects = profile.layout.cellRects(area);
    const auto &layoutCells = profile.layout.cells();
    ww::ui::DisplayList list;
    [self list:&list builtins:YES];
    paint(list, self.font);

    // Empty cells: the logo, centred, at most 60 % of the cell, aspect kept.
    if (wallLogo && wallLogo.size.width > 0 && wallLogo.size.height > 0) {
        for (std::size_t i = 0; i < layoutCells.size(); ++i) {
            const WallCell *wc = findCell(layoutCells[i].id);
            const ww::Rect r = rects[i];
            if (profile.appForCell(layoutCells[i].id) || (wc && wc->showsBuiltin()) ||
                ![self needsToDrawRect:NSMakeRect(r.x, r.y, r.width, r.height)])
                continue;
            const double scale = std::min(r.width * 0.6 / wallLogo.size.width, r.height * 0.6 / wallLogo.size.height);
            const double w = wallLogo.size.width * scale, h = wallLogo.size.height * scale;
            [wallLogo drawInRect:NSMakeRect(r.x + (r.width - w) / 2, r.y + (r.height - h) / 2, w, h)
                        fromRect:NSZeroRect
                       operation:NSCompositingOperationSourceOver
                        fraction:1.0
                  respectFlipped:YES
                           hints:nil];
        }
    }
}

@end

// ---- Admin View window -----------------------------------------------------

@interface AdminViewWidget : NSView
@property(nonatomic) ww::AdminView *admin;
@property(nonatomic, strong) NSFont *font;
@property(nonatomic) CGFloat ascent;
- (void)send:(const ww::ui::InputEvent &)event;
- (void)redrawIfChanged;
@end

@interface WonderWallDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(nonatomic, strong) NSWindow *adminWindow;
@property(nonatomic, strong) AdminViewWidget *adminWidget;
@property(nonatomic, strong) NSWindow *stoyWindow;
@property(nonatomic, strong) NSMutableArray<NSWindow *> *cellMasks; // one per cell scrambled in the profile
@property(nonatomic, strong) NSWindow *wallWindow;
@property(nonatomic, strong) WallView *wallView;
@property(nonatomic, strong) NSTimer *timer;
- (void)openAdmin:(const char *)why;
- (void)layoutWall;
- (void)closeAdmin;
- (void)setStoy:(BOOL)on;
- (void)releaseStoyMemory;
- (void)apply:(const ww::AdminView::Action &)action;
- (void)writeStatus;
- (void)readControl;
- (void)stopAllCells;
- (void)stopCellsExcept:(const std::set<int> &)keep;
- (void)applySavedProfile;
- (void)updateCellMasks;
- (void)applyProfileFromDisk:(const std::string &)message;
- (void)runSelfTest;
@end

static WonderWallDelegate *appDelegate = nil;
static std::unique_ptr<ww::AdminView> adminView;

// The STOY mask. Borderless windows cannot take keyboard focus by default;
// this one can, so the way out works even if the global hotkeys do not
// (another app may own F10, or macOS may refuse the hotkey).
@interface StoyWindow : NSWindow
@end

// F9 scrambles the whole screen, whatever the cells are set to; F9 again
// turns it off. Single cells are scrambled in the profile (Admin View).
static void scrambleKey()
{
    [appDelegate setStoy:!stoyOn];
}

// While the whole screen is scrambled: 0 is TV static, 1 .. 4 the looks v1 .. v4.
static bool scrambleLookKey(unsigned short keyCode)
{
    static const unsigned short digits[] = {29, 18, 19, 20, 21, 23, 22, 26, 28, 25}; // the keys 0 .. 9
    static const unsigned short keypad[] = {82, 83, 84, 85, 86, 87, 88, 89, 91, 92};
    for (int n = 0; n <= ww::image::kMaxStoyLook; ++n) { // 5 .. 9: nothing
        if (keyCode == digits[n] || keyCode == keypad[n]) {
            stoyStyle = static_cast<ww::image::StoyStyle>(n);
            [appDelegate setStoy:YES];
            return true;
        }
    }
    return false;
}

@implementation StoyWindow

- (BOOL)canBecomeKeyWindow
{
    return YES;
}

- (void)keyDown:(NSEvent *)event
{
    const NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
    const NSEventModifierFlags chord = NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagCommand;
    if (event.keyCode == 109 || (event.keyCode == 29 && (mods & chord) == chord))
        [appDelegate openAdmin:"key in STOY"]; // F10 or Ctrl+Option+Cmd+0: also turns STOY off
    else if (event.keyCode == 101 || (event.keyCode == 25 && (mods & chord) == chord))
        scrambleKey(); // F9 or Ctrl+Option+Cmd+9
    else if ((mods & chord) == 0)
        scrambleLookKey(event.keyCode); // 0 .. 4: another look
}

@end

// A scramble mask: the whole screen (F9) or one cell. Each shows its own look,
// made for its own size: TV static (a few noise tiles shown in turn at random
// offsets), a picture (scramble-vN.png, covering it), or the text crawl.
@interface StoyView : NSView
@property(nonatomic, strong) NSTimer *timer;
@property(nonatomic) ww::image::StoyStyle look;
- (void)setRunning:(BOOL)running;
- (void)nextFrame:(NSTimer *)timer;
@end

// B,G,R,255 per pixel = a little-endian 32-bit pixel with an unused top byte.
static CGImageRef imageFromBgra(const std::vector<std::uint8_t> &pixels, int w, int h)
{
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CFDataRef data = CFDataCreate(nullptr, pixels.data(), static_cast<CFIndex>(pixels.size())); // copies
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    CGImageRef image = CGImageCreate(static_cast<std::size_t>(w), static_cast<std::size_t>(h), 8, 32,
                                     static_cast<std::size_t>(w) * 4, space,
                                     static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little) | static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst), provider, nullptr,
                                     false, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    CFRelease(data);
    CGColorSpaceRelease(space);
    return image;
}

// The file of a look next to the profile (read each time a mask is made, so a
// replaced file shows the next time).
static std::string readLookFile(ww::image::StoyStyle look, bool *found)
{
    const std::string dir = logoPath().substr(0, logoPath().size() - std::strlen("logo.png"));
    const std::string file = dir + ww::image::stoyFileName(look);
    std::string bytes, error;
    ww::NativeFileSystem fs;
    *found = fs.read(file, &bytes, &error);
    if (!*found)
        log("scramble %s: cannot read %s (%s), showing a built-in %s", ww::image::stoyStyleName(look), file.c_str(),
            error.c_str(), look == ww::image::StoyStyle::Crawl ? "text" : "broken screen");
    return bytes;
}

// v4: the text, painted once into a column with the system font; every frame
// of every crawl (whole screen or cell) is made from it.
static ww::image::Gray crawlText;
static std::chrono::steady_clock::time_point crawlStart = std::chrono::steady_clock::now();

static void makeCrawlText()
{
    bool found = false;
    const std::vector<std::string> lines = ww::image::crawlLines(readLookFile(ww::image::StoyStyle::Crawl, &found));
    int w = 0, h = 0;
    const int size = 56;
    const ww::ui::DisplayList list = ww::image::crawlColumn(lines, size, macMeasure, &w, &h);
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(pixels.data(), static_cast<std::size_t>(w), static_cast<std::size_t>(h), 8,
                                                 static_cast<std::size_t>(w) * 4, space,
                                                 static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little) |
                                                     static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst));
    CGColorSpaceRelease(space);
    if (context) {
        CGContextTranslateCTM(context, 0, h); // top-left origin, like the core's coordinates
        CGContextScaleCTM(context, 1, -1);
        [NSGraphicsContext saveGraphicsState];
        [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithCGContext:context flipped:YES]];
        paint(list, fontForSize(size));
        [NSGraphicsContext restoreGraphicsState];
        CGContextFlush(context);
        CGContextRelease(context);
    }
    crawlText = ww::image::grayFromBgra(pixels.data(), w, h, w * 4);
    crawlStart = std::chrono::steady_clock::now();
}

@implementation StoyView {
    std::vector<CGImageRef> tiles_;
    std::size_t frame_;
    CGImageRef picture_; // a picture look, or the crawl's current frame
}

- (void)dealloc
{
    [self.timer invalidate];
    if (picture_)
        CGImageRelease(picture_);
    for (CGImageRef tile : tiles_)
        CGImageRelease(tile);
}

- (void)makeTiles
{
    for (std::uint32_t seed = 1; seed <= 6; ++seed) {
        if (CGImageRef image = imageFromBgra(ww::image::noiseTile(256, seed * 2654435761u, 2), 256, 256))
            tiles_.push_back(image);
    }
}

- (void)setPicture:(CGImageRef)picture
{
    if (picture_)
        CGImageRelease(picture_);
    picture_ = picture;
}

// The crawl at this view's size in points (light enough for 30 frames a second).
- (void)crawlFrame
{
    const int w = std::max(1, static_cast<int>(self.bounds.size.width)), h = std::max(1, static_cast<int>(self.bounds.size.height));
    std::vector<std::uint8_t> frame;
    ww::image::crawlFrame(crawlText, w, h, std::chrono::duration<double>(std::chrono::steady_clock::now() - crawlStart).count(),
                          &frame);
    [self setPicture:imageFromBgra(frame, w, h)];
}

// Starts (or stops) the look: pictures are made now, at this view's size.
- (void)setRunning:(BOOL)running
{
    [self.timer invalidate];
    self.timer = nil;
    [self setPicture:nil];
    if (!running)
        return;
    const bool crawl = self.look == ww::image::StoyStyle::Crawl;
    if (crawl) {
        if (crawlText.pixels.empty())
            makeCrawlText();
        [self crawlFrame];
    } else if (self.look != ww::image::StoyStyle::Static) { // a still picture: no timer
        const CGFloat scale = self.window ? self.window.backingScaleFactor : 1; // sharp on Retina
        const int w = std::max(1, static_cast<int>(self.bounds.size.width * scale));
        const int h = std::max(1, static_cast<int>(self.bounds.size.height * scale));
        bool found = false;
        const std::string png = readLookFile(self.look, &found);
        [self setPicture:imageFromBgra(ww::image::stoyPicture(self.look, w, h, arc4random(), png), w, h)];
        [self setNeedsDisplay:YES];
        return;
    }
    if (tiles_.empty() && !crawl)
        [self makeTiles];
    self.timer = [NSTimer scheduledTimerWithTimeInterval:crawl ? 1.0 / 30 : 1.0 / 15
                                                  target:self
                                                selector:@selector(nextFrame:)
                                                userInfo:nil
                                                 repeats:YES];
    [self setNeedsDisplay:YES];
}

- (void)nextFrame:(NSTimer *)timer
{
    (void)timer;
    ++frame_;
    if (self.look == ww::image::StoyStyle::Crawl)
        [self crawlFrame];
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    CGContextRef context = [NSGraphicsContext currentContext].CGContext;
    if (self.look != ww::image::StoyStyle::Static && picture_) {
        CGContextDrawImage(context, self.bounds, picture_);
        return;
    }
    if (tiles_.empty()) {
        [NSColor.grayColor setFill];
        NSRectFill(self.bounds);
        return;
    }
    CGImageRef tile = tiles_[frame_ % tiles_.size()];
    const CGFloat size = 256;
    const CGFloat dx = -static_cast<CGFloat>(arc4random_uniform(256)), dy = -static_cast<CGFloat>(arc4random_uniform(256));
    CGContextSetInterpolationQuality(context, kCGInterpolationNone);
    CGContextSaveGState(context);
    CGContextClipToRect(context, self.bounds);
    CGContextDrawTiledImage(context, CGRectMake(dx, dy, size, size), tile);
    CGContextRestoreGState(context);
}

@end

@implementation AdminViewWidget {
    ww::ui::DisplayList shown_; // what redrawIfChanged last asked to have drawn
}

- (BOOL)isFlipped
{
    return YES; // top-left origin, like the core's coordinates
}

- (BOOL)acceptsFirstResponder
{
    return YES;
}

- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    if (!self.admin)
        return;
    ww::ui::DisplayList list;
    self.admin->render(&list, cellState);
    paint(list, self.font);
}

// Four times a second: the cells' states and what was fetched may be new.
- (void)redrawIfChanged
{
    if (!self.admin)
        return;
    ww::ui::DisplayList now;
    self.admin->render(&now, cellState);
    if (now == shown_)
        return;
    shown_ = std::move(now);
    [self setNeedsDisplay:YES];
}

- (void)send:(const ww::ui::InputEvent &)event
{
    if (!self.admin)
        return;
    const auto action = self.admin->handle(event);
    [appDelegate apply:action];
    [self setNeedsDisplay:YES];
    [appDelegate writeStatus];
}

- (ww::ui::InputEvent)mouse:(NSEvent *)event kind:(ww::ui::InputEvent::Kind)kind
{
    const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    ww::ui::InputEvent input;
    input.kind = kind;
    input.x = static_cast<int>(p.x);
    input.y = static_cast<int>(p.y);
    input.shift = (event.modifierFlags & NSEventModifierFlagShift) != 0; // a dragged line does not snap
    return input;
}

// Grid lines that can be dragged show a resize pointer.
- (void)updateTrackingAreas
{
    for (NSTrackingArea *area in self.trackingAreas)
        [self removeTrackingArea:area];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
                                                       options:NSTrackingMouseMoved | NSTrackingActiveAlways |
                                                               NSTrackingInVisibleRect
                                                         owner:self
                                                      userInfo:nil]];
    [super updateTrackingAreas];
}

- (void)showCursorFor:(NSEvent *)event
{
    if (!adminView)
        return;
    const ww::ui::InputEvent at = [self mouse:event kind:ww::ui::InputEvent::Kind::MouseMove];
    switch (adminView->cursorAt(at.x, at.y)) {
    case ww::AdminView::Cursor::ResizeColumns: [NSCursor.resizeLeftRightCursor set]; break;
    case ww::AdminView::Cursor::ResizeRows: [NSCursor.resizeUpDownCursor set]; break;
    case ww::AdminView::Cursor::Arrow: [NSCursor.arrowCursor set]; break;
    }
}

- (void)mouseMoved:(NSEvent *)event
{
    [self showCursorFor:event];
}

- (void)mouseDown:(NSEvent *)event
{
    [self send:[self mouse:event kind:ww::ui::InputEvent::Kind::MouseDown]];
}

- (void)mouseDragged:(NSEvent *)event
{
    [self send:[self mouse:event kind:ww::ui::InputEvent::Kind::MouseMove]];
    [self showCursorFor:event];
}

- (void)mouseUp:(NSEvent *)event
{
    [self send:[self mouse:event kind:ww::ui::InputEvent::Kind::MouseUp]];
}

// The mouse wheel or a two-finger swipe scrolls the app list a row at a
// time. A trackpad sends pixels: they add up to rows (about a row's height
// each); a mouse wheel sends lines. scrollingDeltaY already follows the
// user's "natural scrolling" setting; positive moves the content down, so
// the rows go the other way.
- (void)scrollWheel:(NSEvent *)event
{
    static CGFloat pending = 0;
    if (event.phase == NSEventPhaseBegan)
        pending = 0;
    pending -= event.hasPreciseScrollingDeltas ? event.scrollingDeltaY / 30.0 : event.scrollingDeltaY;
    const int rows = static_cast<int>(pending); // toward zero: a part row waits for more
    if (rows == 0)
        return;
    pending -= rows;
    ww::ui::InputEvent input = [self mouse:event kind:ww::ui::InputEvent::Kind::Scroll];
    input.rows = rows;
    [self send:input];
}

- (void)keyDown:(NSEvent *)event
{
    ww::ui::InputEvent input;
    input.kind = ww::ui::InputEvent::Kind::KeyDown;
    switch (event.keyCode) {
    case 123: input.key = ww::ui::Key::Left; break;
    case 124: input.key = ww::ui::Key::Right; break;
    case 125: input.key = ww::ui::Key::Down; break;
    case 126: input.key = ww::ui::Key::Up; break;
    case 36: case 76: input.key = ww::ui::Key::Enter; break;
    case 53: input.key = ww::ui::Key::Escape; break;
    case 109: input.key = ww::ui::Key::F10; break;
    case 48: input.key = ww::ui::Key::Tab; break;
    case 51: input.key = ww::ui::Key::Backspace; break;
    case 117: input.key = ww::ui::Key::Delete; break;
    case 115: input.key = ww::ui::Key::Home; break;
    case 119: input.key = ww::ui::Key::End; break;
    case 101: // F9: scramble the whole screen, as on the other platforms
        scrambleKey();
        return;
    default: {
        // Cmd+V: the clipboard's text, as if typed.
        if ((event.modifierFlags & NSEventModifierFlagCommand) &&
            [event.charactersIgnoringModifiers.lowercaseString isEqualToString:@"v"]) {
            NSString *clip = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
            input.kind = ww::ui::InputEvent::Kind::Text;
            input.text = ww::ui::pastedText(clip.UTF8String ? clip.UTF8String : "");
            if (!input.text.empty())
                [self send:input];
            return;
        }
        // Typed text, after the layout, Shift and Option; not Cmd/Ctrl shortcuts.
        if (event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl))
            return;
        NSString *chars = event.characters;
        const char *utf8 = chars ? chars.UTF8String : nullptr;
        if (!utf8 || !*utf8)
            return;
        for (const char *p = utf8; *p; ++p)
            if (static_cast<unsigned char>(*p) < 0x20 || *p == 0x7f)
                return; // a control character, not text
        // Function and arrow keys come as private-use characters (U+F700..U+F8FF).
        const std::string text = utf8;
        if (text.size() == 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) >= 0x9C && static_cast<unsigned char>(text[1]) <= 0xA3)
            return;
        input.kind = ww::ui::InputEvent::Kind::Text;
        input.text = text;
        break;
    }
    }
    [self send:input];
}

@end

// Global hotkeys: work even when WonderWall is not the active app and the
// screen is black (STOY). F10 is the recovery path on every platform.
enum : UInt32 { kHotKeyF10 = 10, kHotKeyF9 = 9, kHotKeyRecovery = 11, kHotKeyStoy = 12 };

static OSStatus onHotKey(EventHandlerCallRef, EventRef event, void *)
{
    EventHotKeyID hotKey{};
    GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof hotKey, nullptr,
                      &hotKey);
    const UInt32 which = hotKey.id;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (which == kHotKeyF9 || which == kHotKeyStoy) {
            scrambleKey(); // the whole screen
        } else if (appDelegate.adminWindow.visible && adminView && !stoyOn) {
            // Inside Admin View F10 acts as Close, as on the other platforms.
            ww::ui::InputEvent input;
            input.kind = ww::ui::InputEvent::Kind::KeyDown;
            input.key = ww::ui::Key::F10;
            [appDelegate.adminWidget send:input];
        } else {
            [appDelegate openAdmin:"F10"]; // also turns STOY off
        }
    });
    return noErr;
}

namespace {

// Puts every web cell where the layout says (during a fit: every frame).
void placeWebCells()
{
    const ww::Rect area{0, 0, static_cast<int>(wallHost.bounds.size.width), static_cast<int>(wallHost.bounds.size.height)};
    for (const auto &cell : cells)
        if (cell.web) {
            const ww::Rect r = profile.layout.cellRect(cell.id, area);
            cell.web.frame = NSMakeRect(r.x, r.y, r.width, r.height);
        }
    [wallHost setNeedsDisplay:YES]; // clocks, news and empty cells are drawn by the wall
}

// A note at the bottom of the wall for a few seconds, fading in and out.
void showWallNote(NSString *text)
{
    static NSView *note = nil;
    [note removeFromSuperview];
    NSTextField *label = [NSTextField labelWithString:text];
    label.font = [NSFont systemFontOfSize:16 weight:NSFontWeightMedium];
    label.textColor = NSColor.whiteColor;
    [label sizeToFit];
    const NSSize size = NSMakeSize(label.frame.size.width + 36, label.frame.size.height + 20);
    const NSRect bounds = wallHost.bounds;
    const CGFloat y = wallHost.isFlipped ? bounds.size.height - size.height - 28 : 28;
    note = [[NSView alloc] initWithFrame:NSMakeRect((bounds.size.width - size.width) / 2, y, size.width, size.height)];
    note.wantsLayer = YES;
    note.layer.backgroundColor = [NSColor colorWithWhite:0.08 alpha:0.85].CGColor;
    note.layer.cornerRadius = 12;
    label.frame = NSMakeRect(18, 10, label.frame.size.width, label.frame.size.height);
    [note addSubview:label];
    note.alphaValue = 0;
    [wallHost addSubview:note positioned:NSWindowAbove relativeTo:nil];
    NSView *shown = note;
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
        context.duration = 0.3;
        shown.animator.alphaValue = 1;
    }];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(7 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        [NSAnimationContext
            runAnimationGroup:^(NSAnimationContext *context) {
                context.duration = 0.6;
                shown.animator.alphaValue = 0;
            }
            completionHandler:^{
                [shown removeFromSuperview];
            }];
    });
}

bool fitting = false; // a fit is being animated

// A web cell plays a video of this shape filling it (0: none). When the
// cell is a little off, the rows or columns glide to where it fits, the cell
// lights up and a note says what happened. Not while Admin View is open.
void glideTo(const ww::fitting::VideoFit::Change &change);

void fitVideo(int cellId, double shape)
{
    if (fitting || stoyOn || !wallHost || (appDelegate.adminWindow.visible && adminView))
        return;
    const ww::Rect area{0, 0, static_cast<int>(wallHost.bounds.size.width), static_cast<int>(wallHost.bounds.size.height)};
    ww::fitting::VideoFit::Change change;
    if (!videoFit.videoShown(profile.layout, area, cellId, shape, &change))
        return;
    log("cell %d: its %s video fits the cells again: %s", cellId, ww::fitting::aspectName(shape).c_str(),
        change.message.c_str());
    glideTo(change);
}

// Every applet's wish for its cell's shape (app.json "size"), fitted
// together with the videos, and a word where a cell has fewer lines than
// its applet would like. A moment after the cells start; later again if
// Admin View is open or the screen is scrambled.
void fitApplets()
{
    if (fitting || stoyOn || !wallHost || (appDelegate.adminWindow.visible && adminView)) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(NSEC_PER_SEC)), dispatch_get_main_queue(),
                       ^{
                           fitApplets();
                       });
        return;
    }
    const ww::Rect area{0, 0, static_cast<int>(wallHost.bounds.size.width), static_cast<int>(wallHost.bounds.size.height)};
    const ww::ui::Typography type = ww::ui::typographyFor(profile.textSize, area.height);
    ww::fitting::VideoFit::Change change;
    bool moved = false;
    for (const auto &app : profile.apps)
        if (app.aspectMax > 0 && app.problem.empty() &&
            videoFit.appletWants(profile.layout, area, app.cell, app.aspectMin, app.aspectMax, &change))
            moved = true; // each call counts every wish so far: the last change has them all
    const ww::LayoutModel after = moved ? change.layout : profile.layout;
    std::string note = moved ? change.message : std::string();
    for (const auto &app : profile.apps) {
        if (app.minLines <= 0 || !app.problem.empty())
            continue;
        const int lines = ww::fitting::linesThatFit(after.cellRect(app.cell, area).height,
                                                    type.size(static_cast<ww::ui::TextLevel>(app.textLevel)));
        if (lines < app.minLines) {
            const std::string word = "Cell " + std::to_string(app.cell) + " has room for " + std::to_string(lines) +
                                     " lines; " + (app.name.empty() ? std::string("its applet") : "'" + app.name + "'") +
                                     " would like " + std::to_string(app.minLines) + ".";
            log("%s", word.c_str());
            note += (note.empty() ? "" : "  ") + word;
        }
    }
    if (moved) {
        log("applets' wishes fit the cells: %s", change.message.c_str());
        change.message = note;
        glideTo(change);
    } else if (!note.empty()) {
        showWallNote([NSString stringWithUTF8String:note.c_str()]);
    }
}

// The cells glide to `change.layout`; the ones that change shape light up,
// and a note says what happened.
void glideTo(const ww::fitting::VideoFit::Change &change)
{
    if (!layoutBeforeFit)
        layoutBeforeFit = profile.layout;
    fitting = true;
    const ww::LayoutModel from = profile.layout, to = change.layout;
    NSMutableArray<WKWebView *> *lit = [NSMutableArray array]; // the cells that change shape light up
    for (const int id : change.cells)
        if (const WallCell *c = findCell(id); c && c->web) {
            c->web.wantsLayer = YES;
            c->web.layer.borderColor = NSColor.systemGreenColor.CGColor;
            c->web.layer.borderWidth = 3;
            [lit addObject:c->web];
        }
    showWallNote([NSString stringWithUTF8String:change.message.c_str()]);
    const CFAbsoluteTime start = CFAbsoluteTimeGetCurrent(), duration = selfTest ? 0.2 : 0.8;
    [NSTimer scheduledTimerWithTimeInterval:1.0 / 60
                                    repeats:YES
                                      block:^(NSTimer *timer) {
                                          const double t = std::min(1.0, (CFAbsoluteTimeGetCurrent() - start) / duration);
                                          if (!layoutBeforeFit) { // the profile was loaded again meanwhile
                                              [timer invalidate];
                                              fitting = false;
                                              return;
                                          }
                                          const double eased = t * t * (3 - 2 * t);
                                          profile.layout = t < 1 ? ww::fitting::blend(from, to, eased) : to;
                                          placeWebCells();
                                          if (t < 1)
                                              return;
                                          [timer invalidate];
                                          fitting = false;
                                          [appDelegate updateCellMasks];
                                          placeWindows();
                                          dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                                                       static_cast<int64_t>(1.5 * NSEC_PER_SEC)),
                                                         dispatch_get_main_queue(), ^{
                                                             for (WKWebView *web in lit)
                                                                 web.layer.borderWidth = 0;
                                                         });
                                      }];
}

} // namespace

@implementation WonderWallDelegate

- (void)registerHotKeys
{
    EventTypeSpec spec = {kEventClassKeyboard, kEventHotKeyPressed};
    InstallApplicationEventHandler(&onHotKey, 1, &spec, nullptr, nullptr);
    EventHotKeyRef ref = nullptr;
    const OSType signature = 'WWal';
    RegisterEventHotKey(kVK_F10, 0, EventHotKeyID{signature, kHotKeyF10}, GetApplicationEventTarget(), 0, &ref);
    RegisterEventHotKey(kVK_F9, 0, EventHotKeyID{signature, kHotKeyF9}, GetApplicationEventTarget(), 0, &ref);
    // MacBook keyboards send F9/F10 only with fn; Ctrl+Option+Cmd+0 and +9 need no fn.
    RegisterEventHotKey(kVK_ANSI_0, controlKey | optionKey | cmdKey, EventHotKeyID{signature, kHotKeyRecovery},
                        GetApplicationEventTarget(), 0, &ref);
    RegisterEventHotKey(kVK_ANSI_9, controlKey | optionKey | cmdKey, EventHotKeyID{signature, kHotKeyStoy},
                        GetApplicationEventTarget(), 0, &ref);
    log("hotkeys: F10 or Ctrl+Option+Cmd+0 opens Admin View (and turns STOY off), F9 or Ctrl+Option+Cmd+9 scrambles the whole screen, 0 .. 4 then pick the look");
}

- (void)buildMenu
{
    // Without a menu the app has no visible way to quit once Admin View is closed.
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [bar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"WonderWall"];
    NSMenuItem *admin = [[NSMenuItem alloc] initWithTitle:@"Admin View"
                                                   action:@selector(showAdmin:)
                                            keyEquivalent:@","];
    admin.target = self;
    [appMenu addItem:admin];
    NSMenuItem *stoy = [[NSMenuItem alloc] initWithTitle:@"Scramble on/off"
                                                  action:@selector(toggleStoy:)
                                           keyEquivalent:@"s"];
    stoy.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    stoy.target = self;
    [appMenu addItem:stoy];
    NSMenuItem *wall = [[NSMenuItem alloc] initWithTitle:@"Show only WonderWall (hide other apps)"
                                                  action:@selector(showWall:)
                                           keyEquivalent:@"w"];
    wall.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    wall.target = self;
    [appMenu addItem:wall];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Quit WonderWall (stops all apps)" action:@selector(terminate:) keyEquivalent:@"q"];
    appItem.submenu = appMenu;
    NSApp.mainMenu = bar;
}

- (void)showAdmin:(id)sender
{
    (void)sender;
    [self openAdmin:"menu"];
}

// Size the wall for the current profile. If every cell is drawn by
// WonderWall (web pages, clock, news) it uses the whole screen and hides the
// Dock while WonderWall is active; the menu bar is hidden too, except on a
// screen with a notch, where it sits in the strip beside the camera that
// cannot show anything else anyway.
- (void)layoutWall
{
    const NSRect wall = wallFrame();
    [self.wallWindow setFrame:wall display:YES];
    self.wallView.frame = NSMakeRect(0, 0, wall.size.width, wall.size.height);
    if (!selfTest) {
        NSApplicationPresentationOptions options = NSApplicationPresentationDefault;
        if (wallFullScreen())
            options = notchHeight() > 0
                          ? NSApplicationPresentationHideDock
                          : NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar;
        NSApp.presentationOptions = options;
    }
    [self updateCellMasks]; // cells scrambled in the profile, at their new places
}

- (void)applicationDidBecomeActive:(NSNotification *)note
{
    (void)note;
    showOnlyWall(); // WonderWall in front means only WonderWall on screen
}

- (void)showWall:(id)sender
{
    (void)sender;
    showOnlyWall();
}

- (void)toggleStoy:(id)sender
{
    (void)sender;
    scrambleKey(); // as F9
}

- (void)applicationDidFinishLaunching:(NSNotification *)note
{
    (void)note;
    [self buildMenu];
    [self registerHotKeys];
    const ww::Rect area = screenArea();
    // The Admin View window covers the usable screen, like on the kiosk.
    NSRect frame = [NSScreen mainScreen].visibleFrame;
    self.adminWindow = [[NSWindow alloc] initWithContentRect:frame
                                                   styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                             NSWindowStyleMaskMiniaturizable
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    self.adminWindow.title = @"WonderWall - Admin View";
    self.adminWindow.level = NSModalPanelWindowLevel; // above the masks over scrambled cells
    self.adminWindow.delegate = self;
    self.adminWindow.releasedWhenClosed = NO;
    self.adminWidget = [[AdminViewWidget alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)];
    self.adminWidget.font = [NSFont monospacedSystemFontOfSize:13 weight:NSFontWeightRegular];
    self.adminWindow.contentView = self.adminWidget;
    (void)area;

    // The wall: WonderWall's surface behind the apps. Its level is just above
    // the desktop icons, so app windows are always in front of it while it
    // still hides the desktop. Clicking it makes WonderWall the active app
    // (Cmd+, then opens Admin View).
    const NSRect wall = wallFrame();
    self.wallWindow = [[WallWindow alloc] initWithContentRect:wall
                                                  styleMask:NSWindowStyleMaskBorderless
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    self.wallWindow.level = kCGDesktopIconWindowLevel + 1;
    self.wallWindow.releasedWhenClosed = NO;
    self.wallWindow.backgroundColor = toNSColor(ww::ui::colors::background);
    self.wallWindow.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                         NSWindowCollectionBehaviorStationary |
                                         NSWindowCollectionBehaviorIgnoresCycle;
    self.wallView = [[WallView alloc] initWithFrame:NSMakeRect(0, 0, wall.size.width, wall.size.height)];
    self.wallView.font = [NSFont monospacedSystemFontOfSize:15 weight:NSFontWeightRegular];
    self.wallWindow.contentView = self.wallView;
    wallHost = self.wallView;
    [self layoutWall];
    [self.wallWindow orderFrontRegardless];

    self.stoyWindow = [[StoyWindow alloc] initWithContentRect:[NSScreen mainScreen].frame
                                                  styleMask:NSWindowStyleMaskBorderless
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    self.stoyWindow.backgroundColor = NSColor.grayColor;
    self.stoyWindow.contentView = [[StoyView alloc] initWithFrame:NSMakeRect(0, 0, [NSScreen mainScreen].frame.size.width,
                                                                             [NSScreen mainScreen].frame.size.height)];
    self.stoyWindow.level = NSScreenSaverWindowLevel;
    self.stoyWindow.releasedWhenClosed = NO;
    self.stoyWindow.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                         NSWindowCollectionBehaviorStationary;

    if (!AXIsProcessTrusted()) {
        log("Accessibility permission is missing: apps start, but their windows are not moved into "
            "cells. Allow the terminal you start WonderWall from under System Settings > Privacy & "
            "Security > Accessibility, then start WonderWall again.");
        // Shows the macOS dialog that leads to the right settings page.
        NSDictionary *options = @{(__bridge NSString *)kAXTrustedCheckOptionPrompt : @YES};
        AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
    }

    supervisor->startAll(Clock::now());
    showOnlyWall();
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        fitApplets(); // once the cells are up: the applets' wishes
    });
    // A starting app may bring itself to the front (Chrome does, despite
    // activates = NO). In its first seconds WonderWall takes focus back:
    // WonderWall opens as WonderWall, not as the last app it started.
    [[NSWorkspace sharedWorkspace].notificationCenter
        addObserverForName:NSWorkspaceDidActivateApplicationNotification
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification *note) {
                    NSRunningApplication *app = note.userInfo[NSWorkspaceApplicationKey];
                    for (const auto &cell : cells) {
                        if (cell.app && app && cell.app.processIdentifier == app.processIdentifier &&
                            std::chrono::steady_clock::now() - cell.startedAt < std::chrono::seconds(8)) {
                            [NSApp activateIgnoringOtherApps:YES];
                            return;
                        }
                    }
                }];
    [NSApp activateIgnoringOtherApps:YES];
    [self.wallWindow makeKeyWindow];
    // Admin View opens at start only when there is nothing to show yet or
    // the profile could not be used; otherwise the apps are the point.
    if (profileSource != ww::ProfileSource::Profile)
        [self openAdmin:"the profile could not be used"];
    else if (profile.apps.empty())
        [self openAdmin:"the profile has no apps yet"];
    else
        log("running; Cmd+, opens Admin View, Cmd+Q quits");
    if (startScrambled)
        [self setStoy:YES];

    self.timer = [NSTimer scheduledTimerWithTimeInterval:0.25
                                                  target:self
                                                selector:@selector(tick:)
                                                userInfo:nil
                                                 repeats:YES];
    // News cells move: a ticker scrolls, a carousel slides. Redraw just those
    // cells, about 30 times a second while they move.
    [NSTimer scheduledTimerWithTimeInterval:1.0 / 30
                                     target:self
                                   selector:@selector(animateTickers:)
                                   userInfo:nil
                                    repeats:YES];
    if (selfTest)
        [self runSelfTest];
}

- (void)animateTickers:(NSTimer *)timer
{
    (void)timer;
    const ww::Rect area{0, 0, static_cast<int>(self.wallView.bounds.size.width),
                        static_cast<int>(self.wallView.bounds.size.height)};
    const double now = wallSeconds();
    for (auto &cell : cells) {
        if (!ww::ui::mayMove(cell) && !cell.moving)
            continue; // most cells: no layout to work out
        const ww::Rect r = profile.layout.cellRect(cell.id, area);
        if (ww::ui::nextFrame(&cell, r, now))
            [self.wallView redrawCell:r];
    }
}

- (void)tick:(NSTimer *)timer
{
    if (!watchdog) // the run loop calls this four times a second: it beats here
        watchdog = std::make_unique<ww::Watchdog>([](const std::string &message) { log("%s", message.c_str()); });
    watchdog->beat("timers (placing windows, feeds, status)");
    (void)timer;
    reapChildren();
    fetchFeeds();
    if (self.adminWindow.visible && adminView) // Edit sources' stream test
        fetchFor(adminView->fetcher(wallSeconds()), "Admin View: ", ^{
            [self.adminWidget setNeedsDisplay:YES];
        });
    readPins();
    supervisor->tick(Clock::now());
    placeWindows();
    [self readControl];
    if (++watchTicks >= 4) { // once a second: did someone change the profile or catalog?
        watchTicks = 0;
        static int placeSeconds = 0;
        if (++placeSeconds >= 15) { // where the videos are, to the file at most every 15 s
            placeSeconds = 0;
            saveVideoPlaces();
        }
        ww::NativeFileSystem fs;
        if (logoWatch.changed(fs)) {
            wallLogo = [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:logoPath().c_str()]];
            log("logo %s %s", logoPath().c_str(), wallLogo ? "changed" : "removed");
            [self.wallView setNeedsDisplay:YES];
        }
        if (fileWatch.changed(fs)) {
            const ww::LoadedProfile changed = ww::loadProfile(fs, profilePath);
            if (changed.source != ww::ProfileSource::Profile) {
                log("%s changed but cannot be used (%s); keeping the current profile", profilePath.c_str(),
                    changed.problems.empty() ? "?" : changed.problems.front().c_str());
            } else {
                for (const auto &line : ww::describeProfileChanges(profile, changed.profile))
                    log("profile changed on disk: %s", line.c_str());
                const ww::LoadedSettings catalog = ww::loadSettings(fs, settingsPath);
                for (const auto &line : ww::describeSettingsChanges(loadedSettings, catalog.settings))
                    log("catalog changed on disk: %s", line.c_str());
                log("profile or catalog changed on disk; restarting the apps with it");
                [self applyProfileFromDisk:"The profile was changed from the command line; the apps restarted with it."];
            }
        }
    }
    [self writeStatus];
    if (self.adminWindow.visible)
        [self.adminWidget redrawIfChanged];
    static std::time_t second = 0;
    if (const std::time_t now = std::time(nullptr); now != second) { // the clocks show seconds
        second = now;
        const ww::Rect area{0, 0, static_cast<int>(self.wallView.bounds.size.width),
                            static_cast<int>(self.wallView.bounds.size.height)};
        for (const auto &cell : cells)
            if (cell.ticksEachSecond())
                [self.wallView redrawCell:profile.layout.cellRect(cell.id, area)];
    }
    [self.wallView redrawIfChanged];
}

- (ww::ui::FontMetrics)adminMetrics
{
    NSDictionary *attrs = @{NSFontAttributeName : self.adminWidget.font};
    const NSSize m = [@"M" sizeWithAttributes:attrs];
    ww::ui::FontMetrics metrics;
    metrics.charWidth = static_cast<int>(std::ceil(m.width));
    metrics.lineHeight = static_cast<int>(std::ceil(m.height)) + 2;
    return metrics;
}

- (void)openAdmin:(const char *)why
{
    if (!(self.adminWindow.visible && adminView))
        stoyBeforeAdmin = stoyOn;
    [self setStoy:NO]; // Admin View covers the screen; while scrambled it first only asks
    if (self.adminWindow.visible && adminView) { // already open: just bring it forward
        [self.adminWindow makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        return;
    }
    const ww::Rect bounds{0, 0, static_cast<int>(self.adminWidget.bounds.size.width),
                          static_cast<int>(self.adminWidget.bounds.size.height)};
    ww::Profile saved = profile;
    if (layoutBeforeFit)
        saved.layout = *layoutBeforeFit; // the wall fitted cells to their video: offered below
    adminView = std::make_unique<ww::AdminView>(saved, loadedSettings, bounds, [self adminMetrics]);
    adminView->setVideoShapes(videoFit.videos()); // blue frames for the cells fitted to their video
    {
        ww::NativeFileSystem appsFs;
        adminView->setApplets(ww::findApplets(appsFs, appletsFolder()));
    }
    if (layoutBeforeFit)
        adminView->offerLayout(profile.layout, "The wall fitted cells to their video. Save keeps it, Discard goes back.");
    adminPin.useProfile(profilePath);
    if (loadedSettings.adminPin)
        adminView->requirePin(&adminPin, stoyBeforeAdmin);
    else if (stoyBeforeAdmin)
        adminView->requireConfirmation("Admin View shows the layout and the apps. Open it? (Enter opens, Esc keeps it scrambled)");
    self.adminWidget.admin = adminView.get();
    [self.adminWindow makeKeyAndOrderFront:nil];
    [self.adminWindow makeFirstResponder:self.adminWidget];
    [NSApp activateIgnoringOtherApps:YES];
    if (!AXIsProcessTrusted())
        adminView->setMessage("Accessibility permission missing: windows cannot be moved into cells. "
                              "System Settings > Privacy & Security > Accessibility: allow your terminal, "
                              "then restart WonderWall.");
    [self.adminWidget setNeedsDisplay:YES];
    log("Admin View opened (%s)", why);
}

- (void)closeAdmin
{
    [self.adminWindow orderOut:nil];
    showOnlyWall();
    if (stoyBeforeAdmin) { // back to the mode it was in
        stoyBeforeAdmin = false;
        [self setStoy:YES];
    }
    log("Admin View closed; WonderWall keeps running. Cmd+, or the Dock icon opens it, Cmd+Q quits.");
}

- (BOOL)windowShouldClose:(NSWindow *)window
{
    (void)window;
    // The close button behaves like Admin View's own Close (asks once if unsaved).
    ww::ui::InputEvent input;
    input.kind = ww::ui::InputEvent::Kind::KeyDown;
    input.key = ww::ui::Key::Escape;
    [self.adminWidget send:input];
    return NO;
}

- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)visible
{
    (void)app;
    if (!visible)
        [self openAdmin:"Dock"];
    return YES;
}

// F9: the whole screen, whatever the cells are set to.
// Once no mask runs the crawl, its text goes back to the system (the
// pictures are released by setRunning:NO).
- (void)releaseStoyMemory
{
    if (stoyOn && stoyStyle == ww::image::StoyStyle::Crawl)
        return;
    for (NSWindow *mask in self.cellMasks)
        if (static_cast<StoyView *>(mask.contentView).look == ww::image::StoyStyle::Crawl)
            return;
    crawlText = {};
}

- (void)setStoy:(BOOL)on
{
    stoyOn = on;
    StoyView *view = static_cast<StoyView *>(self.stoyWindow.contentView);
    if (on) {
        view.look = stoyStyle;
        // Take the keyboard as well, so F10/Esc and 0 .. 4 reach the mask directly.
        [NSApp activateIgnoringOtherApps:YES];
        [self.stoyWindow makeKeyAndOrderFront:nil];
        [self.stoyWindow orderFrontRegardless];
        [view setRunning:YES];
        log("scramble on %s", ww::image::stoyStyleName(stoyStyle));
    } else {
        [self.stoyWindow orderOut:nil];
        [view setRunning:NO];
        [self releaseStoyMemory];
        log("scramble off");
    }
}

// Cells scrambled in the profile (Admin View: "Scramble", then
// Save): each is covered by its own mask with its own look, all the time,
// above the apps and below Admin View. Made again whenever the profile or the
// screen changes.
- (void)updateCellMasks
{
    for (NSWindow *mask in self.cellMasks) {
        [static_cast<StoyView *>(mask.contentView) setRunning:NO];
        [mask orderOut:nil];
    }
    if (!self.cellMasks)
        self.cellMasks = [NSMutableArray array];
    [self.cellMasks removeAllObjects];
    crawlText = {}; // a replaced scramble-v4.txt shows
    const NSRect wall = wallFrame();
    const auto rects = profile.layout.cellRects({0, 0, static_cast<int>(wall.size.width), static_cast<int>(wall.size.height)});
    std::string list;
    for (std::size_t i = 0; i < rects.size(); ++i) {
        ww::image::StoyStyle look{};
        const ww::LayoutCell &cell = profile.layout.cells()[i];
        if (cell.scramble.empty() || !ww::image::parseStoyStyle(cell.scramble, &look))
            continue;
        const ww::Rect &r = rects[i];
        const NSRect frame = NSMakeRect(wall.origin.x + r.x, wall.origin.y + wall.size.height - r.y - r.height, r.width, r.height);
        NSWindow *mask = [[NSWindow alloc] initWithContentRect:frame
                                                     styleMask:NSWindowStyleMaskBorderless
                                                       backing:NSBackingStoreBuffered
                                                         defer:NO];
        mask.releasedWhenClosed = NO;
        mask.level = NSFloatingWindowLevel; // over every app window; Admin View is above
        mask.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary;
        mask.title = @"WonderWall scramble cell";
        StoyView *view = [[StoyView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)];
        view.look = look;
        mask.contentView = view;
        [mask orderFrontRegardless];
        [view setRunning:YES];
        [self.cellMasks addObject:mask];
        list += (list.empty() ? "" : ", ") + std::to_string(cell.id) + " (" + cell.scramble + ")";
    }
    [self releaseStoyMemory]; // the masks that went away
    if (!list.empty())
        log("scrambled cells: %s", list.c_str());
}

- (void)apply:(const ww::AdminView::Action &)action
{
    using Kind = ww::AdminView::Action::Kind;
    switch (action.kind) {
    case Kind::Save: {
        ww::NativeFileSystem fs;
        std::string error;
        const bool ok = ww::saveProfile(fs, profilePath, action.profile, &error);
        if (ok)
            for (const auto &line : ww::describeProfileChanges(profile, action.profile))
                log("saved in Admin View: %s", line.c_str());
        adminView->onSaved(ok, error);
        if (ok)
            [self applySavedProfile];
        else
            log("profile save failed: %s", error.c_str());
        break;
    }
    case Kind::SaveSettings: {
        ww::NativeFileSystem fs;
        std::string error;
        const bool ok = ww::saveSettings(fs, settingsPath, action.settings, &error);
        if (ok) {
            for (const auto &line : ww::describeSettingsChanges(loadedSettings, action.settings))
                log("sources saved in Admin View: %s", line.c_str());
            loadedSettings = action.settings;
            // Not a change from outside: the running cells go on until Save.
            fileWatch.reset(fs);
        } else {
            log("saving sources failed: %s", error.c_str());
        }
        const ww::AdminView::Action next = adminView->onSettingsSaved(ok, error); // a Save that starts the approved cells
        if (next.kind != Kind::Nothing)
            [self apply:next];
        break;
    }
    case Kind::RestartCell: supervisor->restart(action.cell, Clock::now()); break;
    case Kind::Close: [self closeAdmin]; break;
    case Kind::Quit:
        log("Quit in Admin View");
        [NSApp terminate:nil];
        break;
    case Kind::Nothing: break;
    }
}

- (void)stopAllCells
{
    [self stopCellsExcept:std::set<int>()];
}

// Stops every cell but those in `keep`, waits up to four seconds for them to
// go and kills what is left.
- (void)stopCellsExcept:(const std::set<int> &)keep
{
    const auto down = [&] {
        for (const auto &status : supervisor->cells())
            if (!keep.count(status.id) &&
                (status.state == ww::CellState::Running || status.state == ww::CellState::Stopping))
                return false;
        return true;
    };
    for (const auto &status : supervisor->cells())
        if (!keep.count(status.id))
            supervisor->stop(status.id, Clock::now());
    const auto deadline = Clock::now() + std::chrono::seconds(4);
    while (Clock::now() < deadline && !down()) {
        reapChildren();
        supervisor->tick(Clock::now());
        usleep(50000);
    }
    for (auto &cell : cells) {
        if (keep.count(cell.id))
            continue;
        if (cell.app)
            [cell.app forceTerminate];
        else if (cell.pid > 0)
            kill(-cell.pid, SIGKILL);
    }
}

// After Save: load the saved profile and restart the cells it changed, in
// this process; a cell that shows the same source as before keeps running
// (a video goes on where it was) and only moves. Admin View stays open with
// the new profile, so the operator sees the result (re-executing WonderWall
// closed it, which looked like a crash).
- (void)applySavedProfile
{
    log("profile saved; restarting the cells it changed");
    [self applyProfileFromDisk:"Saved. Changed cells restart, the others keep running; Close to see them."];
}

// Load profile and catalog from disk; restart the cells whose source
// changed, keep the others running where the new layout puts them.
- (void)applyProfileFromDisk:(const std::string &)message
{
    // What runs now, by cell: its command.
    std::map<int, std::vector<std::string>> running;
    for (const auto &status : supervisor->cells())
        if (status.state == ww::CellState::Running)
            if (const ww::AppSpec *app = profile.appForCell(status.id); app && findCell(status.id))
                running[status.id] = app->command;
    loadEverything();
    std::set<int> keep;
    for (const auto &[id, command] : running)
        if (const ww::AppSpec *app = profile.appForCell(id); app && app->problem.empty() && app->command == command)
            keep.insert(id);
    [self stopCellsExcept:keep];
    std::vector<WallCell> kept;
    for (auto &cell : cells)
        if (keep.count(cell.id))
            kept.push_back(std::move(cell));
    buildCells();
    for (auto &cell : kept)
        if (WallCell *slot = findCell(cell.id))
            *slot = std::move(cell);
    for (const int id : keep) {
        supervisor->adopt(id, Clock::now());
        log("cell %d: same source as before, keeps running", id);
    }
    [self layoutWall];
    placeWebCells();
    placeWindows();
    supervisor->startAll(Clock::now());
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        fitApplets(); // the new profile's applets
    });
    if (adminView && self.adminWindow.visible) {
        const ww::Rect bounds{0, 0, static_cast<int>(self.adminWidget.bounds.size.width),
                              static_cast<int>(self.adminWidget.bounds.size.height)};
        const bool locked = adminView->awaitingConfirmation();
        adminView = std::make_unique<ww::AdminView>(profile, loadedSettings, bounds, [self adminMetrics]);
        if (locked && loadedSettings.adminPin) // it was not opened yet: still not
            adminView->requirePin(&adminPin, stoyBeforeAdmin);
        adminView->setVideoShapes(videoFit.videos());
        {
            ww::NativeFileSystem appsFs;
            adminView->setApplets(ww::findApplets(appsFs, appletsFolder()));
        }
        self.adminWidget.admin = adminView.get();
        adminView->setMessage(profileSource == ww::ProfileSource::Profile
                                  ? message
                                  : "The profile could not be read back: " + profileProblem);
    }
    [self.wallView setNeedsDisplay:YES];
    [self writeStatus];
}

- (void)applicationWillTerminate:(NSNotification *)note
{
    (void)note;
    saveVideoPlaces();
    [self stopAllCells];
    if (!controlPath.empty())
        unlink(controlPath.c_str());
}

- (void)readControl
{
    // The inbox: `wonderwall --profile P --send "stoy on"` (also over SSH)
    // leaves lines in P.commands. Taking the file by renaming it means a line
    // written meanwhile goes to a new file and is never lost.
    const std::string inbox = profilePath + ".commands", taken = inbox + ".taken";
    if (std::rename(inbox.c_str(), taken.c_str()) == 0) {
        std::string text, error;
        // Only a file of this user's own: whoever else could leave lines here
        // could turn scramble off or stop the wall.
        if (!ww::readOwnFile(taken, &text, &error)) {
            log("control: ignored %s: %s", inbox.c_str(), error.c_str());
            text.clear();
        }
        std::remove(taken.c_str());
        controlBuffer += text;
        if (!text.empty() && text.back() != '\n')
            controlBuffer += '\n';
        log("control: commands from %s", inbox.c_str());
    }
    char chunk[512];
    ssize_t n;
    while (controlFd >= 0 && (n = read(controlFd, chunk, sizeof chunk)) > 0) {
        controlBuffer.append(chunk, static_cast<size_t>(n));
        if (controlBuffer.size() > 4096)
            controlBuffer.clear();
    }
    size_t newline;
    while ((newline = controlBuffer.find('\n')) != std::string::npos) {
        std::string line = controlBuffer.substr(0, newline);
        controlBuffer.erase(0, newline + 1);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        const ww::Command command = ww::parseCommand(line);
        switch (command.kind) {
        case ww::Command::Kind::Quit: [NSApp terminate:nil]; return;
        case ww::Command::Kind::Stoy:
            if (!command.style.empty())
                ww::image::parseStoyStyle(command.style, &stoyStyle);
            [self setStoy:command.toggle == ww::Command::Toggle::On ||
                          (command.toggle == ww::Command::Toggle::Flip && !stoyOn)];
            break;
        case ww::Command::Kind::Invalid: log("control: %s", command.error.c_str()); break;
        case ww::Command::Kind::Report: break;
        default: supervisor->apply(command, Clock::now()); break;
        }
    }
}

- (void)writeStatus
{
    if (controlPath.empty())
        return;
    const std::string path = controlPath + ".status";
    const std::string tmp = path + ".tmp";
    std::string text = ww::statusHead(profileSource, profileProblem, settingsLine, stoyOn, stoyStyle, profile.layout);
    text += std::string("admin ") + (self.adminWindow.visible ? "open" : "closed") + "\n";
    text += std::string("accessibility ") + (AXIsProcessTrusted() ? "granted" : "missing") + "\n";
    for (const auto &cell : cells) {
        if (cell.ticker)
            text += ww::statusTicker(cell.id, *cell.ticker);
    }
    for (const auto &cell : cells) {
        const std::string extra = " pid=" + std::to_string(cell.pid) + (cell.placed ? " placed=1" : " placed=0");
        text += supervisor->statusLine(cell.id, extra) + "\n";
    }
    static std::string shown; // written only when it says something new, or somebody removed the file
    if (text == shown && access(path.c_str(), F_OK) == 0)
        return;
    FILE *file = ww::openPrivateFile(tmp, false); // often in /tmp: no links, only for this user
    if (!file)
        return;
    // Put in place only when written whole: a failed write (a full disk)
    // leaves the last status, and is tried again next time.
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (std::fclose(file) != 0 || !written || std::rename(tmp.c_str(), path.c_str()) != 0)
        (void)std::remove(tmp.c_str());
    else
        shown = std::move(text);
}

// --self-test: used by CI on the macOS runner. Drives Admin View through its
// own API, renders it into an image, and exits with 0 or 1.
- (void)runSelfTest
{
    int failures = 0;
    const auto check = [&](bool ok, const char *what) {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        failures += ok ? 0 : 1;
    };
    check(self.adminWindow.visible, "Admin View window is shown");
    check(adminView != nullptr && adminView->profile().layout.cells().size() == 3, "profile has three cells");
    const ww::Rect r2 = adminView->previewCellRect(2);
    ww::ui::InputEvent click;
    click.kind = ww::ui::InputEvent::Kind::MouseDown;
    click.x = r2.x + r2.width / 2;
    click.y = r2.y + r2.height / 2;
    [self.adminWidget send:click];
    check(adminView->selectedCell() == 2, "clicking cell 2 selects it");
    for (const auto &b : adminView->buttons()) {
        if (b.id == "split-h") {
            ww::ui::InputEvent press;
            press.kind = ww::ui::InputEvent::Kind::MouseDown;
            press.x = b.rect.x + 4;
            press.y = b.rect.y + 4;
            [self.adminWidget send:press];
        }
    }
    check(adminView->profile().layout.cells().size() == 4, "Split adds a cell");
    for (const auto &b : adminView->buttons()) {
        if (b.id == "insert-row") {
            ww::ui::InputEvent press;
            press.kind = ww::ui::InputEvent::Kind::MouseDown;
            press.x = b.rect.x + 4;
            press.y = b.rect.y + 4;
            [self.adminWidget send:press];
            break;
        }
    }
    check(adminView->profile().layout.cells().size() > 4, "+ Row adds cells");
    check(self.wallWindow.visible, "the wall is shown behind the apps");

    // Render the view into a bitmap: proves the drawing code runs on macOS.
    NSBitmapImageRep *bitmap = [self.adminWidget bitmapImageRepForCachingDisplayInRect:self.adminWidget.bounds];
    [self.adminWidget cacheDisplayInRect:self.adminWidget.bounds toBitmapImageRep:bitmap];
    NSData *png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    const char *out = std::getenv("WW_SELFTEST_PNG");
    if (out && png)
        [png writeToFile:[NSString stringWithUTF8String:out] atomically:YES];
    check(png.length > 1000, "Admin View renders to an image");
    NSColor *centre = [bitmap colorAtX:static_cast<NSInteger>(r2.x + 4) y:static_cast<NSInteger>(r2.y + 40)];
    check(centre != nil, "rendered pixels can be read back");

    // Save applies the profile in this process and keeps Admin View open.
    const std::size_t wanted = adminView->profile().layout.cells().size();
    for (const auto &b : adminView->buttons()) {
        if (b.id == "save") {
            ww::ui::InputEvent press;
            press.kind = ww::ui::InputEvent::Kind::MouseDown;
            press.x = b.rect.x + 4;
            press.y = b.rect.y + 4;
            [self.adminWidget send:press];
            break;
        }
    }
    check(profile.layout.cells().size() == wanted && cells.size() == wanted, "Save loads the saved layout");
    check(self.adminWindow.visible && adminView && !adminView->dirty() &&
              adminView->message().find("Saved") == 0,
          "Admin View stays open after Save and says so");
    // The wall: with logo.png next to the profile, empty cells show it.
    if (wallLogo) {
        [self.wallView setNeedsDisplay:YES];
        NSBitmapImageRep *wall = [self.wallView bitmapImageRepForCachingDisplayInRect:self.wallView.bounds];
        [self.wallView cacheDisplayInRect:self.wallView.bounds toBitmapImageRep:wall];
        if (const char *wallOut = std::getenv("WW_SELFTEST_WALL_PNG"))
            [[wall representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                writeToFile:[NSString stringWithUTF8String:wallOut]
                 atomically:YES];
        // Count non-background pixels in the middle of an empty cell.
        const ww::Rect r = profile.layout.cellRects(
            {0, 0, static_cast<int>(self.wallView.bounds.size.width), static_cast<int>(self.wallView.bounds.size.height)})[0];
        const double sx = wall.pixelsWide / self.wallView.bounds.size.width;
        int drawn = 0, total = 0;
        for (int y = r.y + r.height * 2 / 5; y < r.y + r.height * 3 / 5; y += 3) {
            for (int x = r.x + r.width / 5; x < r.x + r.width * 4 / 5; x += 3) {
                NSColor *px = [[wall colorAtX:static_cast<NSInteger>(x * sx) y:static_cast<NSInteger>(y * sx)]
                    colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
                const ww::ui::Color bg = ww::ui::colors::background;
                ++total;
                if (px && std::fabs(px.redComponent * 255 - bg.r) + std::fabs(px.blueComponent * 255 - bg.b) > 40)
                    ++drawn;
            }
        }
        check(total > 0 && drawn * 20 > total, "an empty cell shows logo.png");
    } else {
        std::printf("note: no logo.png next to the profile; logo check skipped\n");
    }

    // A web cell: a browser --app command is shown by WonderWall itself.
    {
        std::string error;
        const std::vector<std::string> web = {"/Applications/Google Chrome.app",
                                              "--app=data:text/html,<body style='margin:0;background:rgb(0,200,0)'>"};
        const bool started = backend.start(1, web, &error);
        WallCell *cell = findCell(1);
        check(started && cell && cell->web && cell->web.superview == self.wallView, "a --app cell becomes a web view in the wall");
        __block NSImage *shot = nil;
        __block bool loaded = false;
        const auto deadline = Clock::now() + std::chrono::seconds(15);
        while (cell && cell->web && !loaded && Clock::now() < deadline) {
            [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
            loaded = !cell->web.loading && cell->web.estimatedProgress >= 1.0;
        }
        if (loaded) {
            __block bool done = false;
            [cell->web takeSnapshotWithConfiguration:nil
                                   completionHandler:^(NSImage *image, NSError *) {
                                       shot = image;
                                       done = true;
                                   }];
            while (!done && Clock::now() < deadline)
                [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
        }
        bool green = false;
        if (shot) {
            NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithData:shot.TIFFRepresentation];
            NSColor *c = [[rep colorAtX:rep.pixelsWide / 2 y:rep.pixelsHigh / 2] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            green = c && c.greenComponent > 0.6 && c.redComponent < 0.3 && c.blueComponent < 0.3;
        }
        check(green, "the web cell shows the page, edge to edge");
        NSButton *speaker = cell ? cell->soundButton : nil;
        check(speaker && speaker.superview == cell->web && speaker.hidden && audioFocus.muted(1),
              "a web cell starts muted, its speaker hidden until the page plays sound");
        if (speaker) {
            const NSRect s = speaker.frame, b = cell->web.bounds;
            const bool top = cell->web.isFlipped ? s.origin.y < 60 : NSMaxY(s) > b.size.height - 60;
            check(s.origin.x < 60 && top, "the speaker sits in the top left corner");
            [speaker performClick:nil];
            check(!audioFocus.muted(1) && !speaker.hidden, "a click on the speaker lets the cell be heard");
            [speaker performClick:nil];
            check(audioFocus.muted(1) && speaker.hidden, "a second click mutes it again");
        }
        // A video a little off the cell's shape: the cell glides to fit it,
        // and Admin View offers the change for Save.
        if (cell && cell->web) {
            const bool adminShown = self.adminWindow.visible;
            [self.adminWindow orderOut:nil];
            const ww::Rect area{0, 0, static_cast<int>(self.wallView.bounds.size.width),
                                static_cast<int>(self.wallView.bounds.size.height)};
            const ww::LayoutModel before = profile.layout;
            const ww::Rect r = profile.layout.cellRect(1, area);
            const double shape = static_cast<double>(r.width) / r.height * 1.15;
            fitVideo(1, shape); // reported twice: a shape that stays
            fitVideo(1, shape);
            const bool started = fitting;
            const auto until = Clock::now() + std::chrono::seconds(2);
            while (fitting && Clock::now() < until)
                [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
            const ww::Rect fitted = profile.layout.cellRect(1, area);
            const NSRect frame = cell->web ? cell->web.frame : NSZeroRect;
            check(started && !fitting && std::fabs(ww::fitting::mismatch(fitted, shape)) < 0.02 &&
                      std::fabs(frame.size.width - fitted.width) < 1 && std::fabs(frame.size.height - fitted.height) < 1,
                  "a cell playing a video a little off its shape glides to fit it");
            fitVideo(1, shape);
            check(!fitting, "it fits once");
            ww::Profile saved = profile;
            saved.layout = before;
            ww::AdminView offered(saved, loadedSettings, area);
            offered.offerLayout(profile.layout, "fitted");
            check(offered.dirty() && layoutBeforeFit && layoutBeforeFit->toJson() == before.toJson(),
                  "Admin View offers the fitted layout for Save");
            profile.layout = before; // back as it was for the checks below
            layoutBeforeFit.reset();
            videoFit.reset();
            placeWebCells();
            if (adminShown)
                [self.adminWindow orderFront:nil];
        }
        backend.requestStop(1);
        check(cell && !cell->web && cell->webExited, "stopping a web cell removes the page");
    }
    // Where a video was: a page that loads again goes on there, and a page
    // that plays tells where it is. The page's video is an hour long, faked
    // by the test once the page is there (WebKit on macOS 26 runs no script
    // of a data: page of its own; what the test evaluates it runs).
    {
        const auto at = [](const std::string &time) { // a page of its own for each time
            return "data:text/html,<video></video><!--" + time + "-->";
        };
        const auto run = [](WallCell *cell, NSString *script) { // the result as text, or empty
            __block std::string value;
            __block bool done = false;
            [cell->web evaluateJavaScript:script
                        completionHandler:^(id result, NSError *) {
                            if (result)
                                value = [result description].UTF8String ?: "";
                            done = true;
                        }];
            for (auto until = Clock::now() + std::chrono::seconds(2); !done && Clock::now() < until;)
                [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
            return value;
        };
        // The video, once: an hour long, ready, at `time` seconds.
        const auto fake = [&](WallCell *cell, int time) {
            run(cell, [NSString stringWithFormat:
                                    @"(() => { const v = document.querySelector('video'); if (!v || window.__fake) return;"
                                     " window.__fake = true; let t = %d;"
                                     " Object.defineProperty(v, 'duration', {get: () => 3600});"
                                     " Object.defineProperty(v, 'readyState', {get: () => 4});"
                                     " Object.defineProperty(v, 'currentTime', {get: () => t, set: (x) => { t = x; }}); })()",
                                    time]);
        };
        const auto explain = [&](WallCell *cell) { // what the page saw, when a check fails
            std::printf("  page: %s\n",
                        !cell || !cell->web
                            ? "(none)"
                            : run(cell, @"(() => { const v = document.querySelector('video'); return JSON.stringify({fake: "
                                         "!!window.__fake, script: !!window.__wwPlace, want: window.__wwResumeAt || null, "
                                         "d: v && v.duration, rs: v && v.readyState, t: v && v.currentTime}); })()")
                                  .c_str());
        };
        // The page must be seen: WebKit holds back the timers of a covered page.
        const bool adminShown = self.adminWindow.visible;
        [self.adminWindow orderOut:nil];
        const std::string resumed = at("resume");
        videoPlaces.remember(resumed, 600, 3600, static_cast<std::int64_t>(std::time(nullptr)));
        std::string error;
        backend.start(1, {"/Applications/Google Chrome.app", "--app=" + resumed}, &error);
        WallCell *cell = findCell(1);
        std::string t;
        for (auto until = Clock::now() + std::chrono::seconds(10); cell && cell->web && Clock::now() < until && t != "600";) {
            [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
            fake(cell, 0);
            t = run(cell, @"String(document.querySelector('video').currentTime)");
        }
        check(t == "600", "a page that loads again goes on where its video was");
        if (t != "600")
            explain(cell);
        backend.requestStop(1);
        const std::string told = at("told");
        backend.start(1, {"/Applications/Google Chrome.app", "--app=" + told}, &error);
        cell = findCell(1);
        for (auto until = Clock::now() + std::chrono::seconds(10); cell && cell->web && Clock::now() < until && !videoPlaces.placeFor(told);) {
            [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
            fake(cell, 700);
        }
        const auto place = videoPlaces.placeFor(told);
        check(place && place->time == 700 && place->duration == 3600, "a page that plays tells where its video is");
        if (!place)
            explain(cell);
        backend.requestStop(1);
        videoPlaces = {};
        videoPlacesDirty = false; // nothing of this in the file
        if (adminShown)
            [self.adminWindow orderFront:nil];
    }
    // The clock: drawn by the wall in its cell, no process.
    {
        std::string error;
        const bool started = backend.start(2, {"wonderwall:clock", "tenths"}, &error);
        WallCell *cell = findCell(2);
        check(started && cell && cell->clock && cell->clockTenths && cell->pid == 0,
              "the clock (with tenths) starts without a process");
        NSBitmapImageRep *wall = [self.wallView bitmapImageRepForCachingDisplayInRect:self.wallView.bounds];
        [self.wallView cacheDisplayInRect:self.wallView.bounds toBitmapImageRep:wall];
        if (const char *clockOut = std::getenv("WW_SELFTEST_CLOCK_PNG"))
            [[wall representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                writeToFile:[NSString stringWithUTF8String:clockOut]
                 atomically:YES];
        const ww::Rect r = profile.layout.cellRect(
            2, {0, 0, static_cast<int>(self.wallView.bounds.size.width), static_cast<int>(self.wallView.bounds.size.height)});
        const double sx = wall.pixelsWide / self.wallView.bounds.size.width;
        int bright = 0; // every pixel: in a small cell few are lit, and how many depends on the time
        for (int y = r.y; y < r.y + r.height; ++y)
            for (int x = r.x; x < r.x + r.width; ++x) {
                NSColor *px = [[wall colorAtX:static_cast<NSInteger>(x * sx) y:static_cast<NSInteger>(y * sx)]
                    colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
                bright += px && px.greenComponent > 0.7 ? 1 : 0;
            }
        check(bright > 50, "the clock cell shows its digits");
        backend.requestStop(2);
        check(cell && !cell->clock && cell->builtinExited, "stopping the clock reports an exit");
    }
    // The countdown: drawn by the wall, the digits white, yellow, then red towards zero.
    {
        std::string error;
        const std::time_t soon = std::time(nullptr) + 2 * 3600 + 5 * 60;
        const bool started =
            backend.start(1, {"wonderwall:countdown", ww::ui::countdownTargetLabel(soon)}, &error);
        WallCell *cell = findCell(1);
        check(started && cell && cell->countdown && cell->pid == 0, "the countdown starts without a process");
        cell->countdownWindow = 2 * (cell->countdownTarget - ww::ui::epochSeconds()); // halfway to red
        [self.wallView setNeedsDisplay:YES];
        NSBitmapImageRep *wall = [self.wallView bitmapImageRepForCachingDisplayInRect:self.wallView.bounds];
        [self.wallView cacheDisplayInRect:self.wallView.bounds toBitmapImageRep:wall];
        if (const char *countdownOut = std::getenv("WW_SELFTEST_COUNTDOWN_PNG"))
            [[wall representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                writeToFile:[NSString stringWithUTF8String:countdownOut]
                 atomically:YES];
        const ww::Rect r = profile.layout.cellRect(
            1, {0, 0, static_cast<int>(self.wallView.bounds.size.width), static_cast<int>(self.wallView.bounds.size.height)});
        const double sx = wall.pixelsWide / self.wallView.bounds.size.width;
        int reddish = 0;
        for (int y = r.y; y < r.y + r.height; y += 2)
            for (int x = r.x; x < r.x + r.width; x += 2) {
                NSColor *px = [[wall colorAtX:static_cast<NSInteger>(x * sx) y:static_cast<NSInteger>(y * sx)]
                    colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
                reddish += px && px.redComponent > 0.8 && px.greenComponent > 0.6 && px.blueComponent < 0.4 ? 1 : 0;
            }
        check(reddish > 50, "the countdown shows its digits, yellow halfway to zero");
        backend.requestStop(1);
        check(!cell->countdown && cell->builtinExited, "stopping the countdown reports an exit");
        check(!backend.start(1, {"wonderwall:countdown", "soon"}, &error) && !error.empty(),
              "a countdown to a time it cannot read does not start");
    }
    // Days without incidents: a sign with a yellow note over its number.
    {
        std::string error;
        const bool started = backend.start(1, {"wonderwall:incidents"}, &error);
        WallCell *cell = findCell(1);
        check(started && cell && cell->incidents && cell->pid == 0, "the incidents sign starts without a process");
        [self.wallView setNeedsDisplay:YES];
        NSBitmapImageRep *wall = [self.wallView bitmapImageRepForCachingDisplayInRect:self.wallView.bounds];
        [self.wallView cacheDisplayInRect:self.wallView.bounds toBitmapImageRep:wall];
        if (const char *signOut = std::getenv("WW_SELFTEST_INCIDENTS_PNG"))
            [[wall representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                writeToFile:[NSString stringWithUTF8String:signOut]
                 atomically:YES];
        const ww::Rect r = profile.layout.cellRect(
            1, {0, 0, static_cast<int>(self.wallView.bounds.size.width), static_cast<int>(self.wallView.bounds.size.height)});
        const double sx = wall.pixelsWide / self.wallView.bounds.size.width;
        int yellow = 0;
        for (int y = r.y; y < r.y + r.height; y += 2)
            for (int x = r.x; x < r.x + r.width; x += 2) {
                NSColor *px = [[wall colorAtX:static_cast<NSInteger>(x * sx) y:static_cast<NSInteger>(y * sx)]
                    colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
                yellow += px && px.redComponent > 0.9 && px.greenComponent > 0.8 && px.blueComponent < 0.6 ? 1 : 0; // the sign is ~0.9 blue
            }
        check(yellow > 200, "the sign shows its yellow note");
        backend.requestStop(1);
        check(!cell->incidents && cell->builtinExited, "stopping the sign reports an exit");
    }
    // The globe in cell 1 (the tall one), facing Oslo, with a red pin there
    // from a pins file next to the profile.
    {
        const std::string pinsPath = profilePath + ".pins.json";
        FILE *pins = std::fopen(pinsPath.c_str(), "w");
        std::fputs("{\"pins\": [{\"name\": \"Oslo\", \"lat\": 59.91, \"lon\": 10.75, \"status\": \"alert\"},"
                   " {\"name\": \"Tokyo\", \"lat\": 35.68, \"lon\": 139.69}]}",
                   pins);
        std::fclose(pins);
        const std::string file = pinsPath.substr(pinsPath.find_last_of('/') + 1);
        std::string error;
        const bool started =
            backend.start(1, {"wonderwall:globe", "rotate=0", "focus=50,10", "pins=" + file}, &error);
        WallCell *cell = findCell(1);
        check(started && cell && cell->globe && cell->pid == 0, "the globe starts without a process");
        readPins();
        check(cell && cell->globe && cell->globe->pins().size() == 2, "the globe reads its pins file");
        [self.wallView setNeedsDisplay:YES];
        NSBitmapImageRep *wall = [self.wallView bitmapImageRepForCachingDisplayInRect:self.wallView.bounds];
        [self.wallView cacheDisplayInRect:self.wallView.bounds toBitmapImageRep:wall];
        if (const char *globeOut = std::getenv("WW_SELFTEST_GLOBE_PNG"))
            [[wall representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                writeToFile:[NSString stringWithUTF8String:globeOut]
                 atomically:YES];
        const ww::Rect r = profile.layout.cellRect(
            1, {0, 0, static_cast<int>(self.wallView.bounds.size.width), static_cast<int>(self.wallView.bounds.size.height)});
        const double sx = wall.pixelsWide / self.wallView.bounds.size.width;
        int coast = 0, red = 0;
        for (int y = r.y; y < r.y + r.height; ++y)
            for (int x = r.x; x < r.x + r.width; ++x) {
                NSColor *px = [[wall colorAtX:static_cast<NSInteger>(x * sx) y:static_cast<NSInteger>(y * sx)]
                    colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
                if (!px)
                    continue;
                coast += px.greenComponent > 0.6 && px.blueComponent > 0.5 && px.redComponent < 0.6 ? 1 : 0;
                red += px.redComponent > 0.8 && px.greenComponent < 0.5 && px.blueComponent < 0.5 ? 1 : 0; // ~0.41 after P3
            }
        check(coast > 100, "the globe draws coastlines");
        check(red > 5, "the globe shows the red pin over Oslo");
        backend.requestStop(1);
        check(cell && !cell->globe && cell->builtinExited, "stopping the globe reports an exit");
        std::remove(pinsPath.c_str());
    }
    // News: a local feed (file://) in cell 1, the tall one, shown as a carousel.
    {
        const std::string feedPath = profilePath + ".feed.xml";
        FILE *feed = std::fopen(feedPath.c_str(), "w");
        std::fputs("<rss><channel><title>Test</title><item><title>First story</title>"
                   "<description>Something happened.</description></item>"
                   "<item><title>Second story</title></item></channel></rss>",
                   feed);
        std::fclose(feed);
        std::string error;
        const bool started = backend.start(1, {"wonderwall:rss", "file://" + feedPath}, &error);
        WallCell *cell = findCell(1);
        fetchFeeds();
        check(started && cell && cell->ticker && cell->ticker->items().size() == 2, "a news cell reads its feed");
        [self.wallView setNeedsDisplay:YES];
        NSBitmapImageRep *wall = [self.wallView bitmapImageRepForCachingDisplayInRect:self.wallView.bounds];
        [self.wallView cacheDisplayInRect:self.wallView.bounds toBitmapImageRep:wall];
        if (const char *newsOut = std::getenv("WW_SELFTEST_NEWS_PNG"))
            [[wall representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                writeToFile:[NSString stringWithUTF8String:newsOut]
                 atomically:YES];
        const ww::Rect r = profile.layout.cellRect(
            1, {0, 0, static_cast<int>(self.wallView.bounds.size.width), static_cast<int>(self.wallView.bounds.size.height)});
        const double sx = wall.pixelsWide / self.wallView.bounds.size.width;
        int bright = 0;
        for (int y = r.y; y < r.y + r.height; y += 2)
            for (int x = r.x; x < r.x + r.width; x += 2) {
                NSColor *px = [[wall colorAtX:static_cast<NSInteger>(x * sx) y:static_cast<NSInteger>(y * sx)]
                    colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
                bright += px && px.greenComponent > 0.7 ? 1 : 0;
            }
        check(bright > 100, "the news cell shows the story");
        backend.requestStop(1);
        check(cell && !cell->ticker && cell->builtinExited, "stopping a news cell reports an exit");
        std::remove(feedPath.c_str());
    }
    // STOY: television static, not a black screen.
    {
        [self setStoy:YES];
        StoyView *view = static_cast<StoyView *>(self.stoyWindow.contentView);
        NSBitmapImageRep *a = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
        [view cacheDisplayInRect:view.bounds toBitmapImageRep:a];
        NSBitmapImageRep *b = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
        [view nextFrame:nil];
        [view cacheDisplayInRect:view.bounds toBitmapImageRep:b];
        int levels[256] = {}, distinct = 0, changed = 0, samples = 0;
        for (NSInteger y = 0; y < a.pixelsHigh; y += 37)
            for (NSInteger x = 0; x < a.pixelsWide; x += 41) {
                NSUInteger pa[4] = {}, pb[4] = {};
                [a getPixel:pa atX:x y:y];
                [b getPixel:pb atX:x y:y];
                if (levels[pa[0] & 255]++ == 0)
                    ++distinct;
                changed += pa[0] != pb[0] ? 1 : 0;
                ++samples;
            }
        check(stoyOn && view.timer != nil, "STOY animates");
        check(distinct > 32, "STOY shows static, not a black screen");
        check(changed * 2 > samples, "STOY's static changes from frame to frame");
        [self setStoy:NO];
        check(!stoyOn && view.timer == nil, "STOY off stops the animation");
        // The broken-screen looks: one still picture, in colour.
        for (const auto style : {ww::image::StoyStyle::V1, ww::image::StoyStyle::V2}) {
            stoyStyle = style;
            [self setStoy:YES];
            NSBitmapImageRep *rep = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
            [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
            int coloured = 0, bright = 0;
            for (NSInteger y = 0; y < rep.pixelsHigh; y += 3)
                for (NSInteger x = 0; x < rep.pixelsWide; x += 7) {
                    NSUInteger p[4] = {};
                    [rep getPixel:p atX:x y:y];
                    coloured += std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) > 80 ? 1 : 0;
                    bright += p[0] > 180 && p[1] > 180 && p[2] > 180 ? 1 : 0;
                }
            const bool lcd = style == ww::image::StoyStyle::V1; // no scramble-vN.png here: the built-in pictures
            check(view.timer == nil && (lcd ? coloured > 200 : bright > 50),
                  lcd ? "STOY v1 without scramble-v1.png shows a built-in broken LCD" : "STOY v2 without scramble-v2.png shows cracked glass");
            [self setStoy:NO];
        }
        // v4: the text crawl animates, in gold over the stars.
        stoyStyle = ww::image::StoyStyle::Crawl;
        [self setStoy:YES];
        int gold = 0;
        for (int frame = 0; frame < 2; ++frame) { // the text enters from the bottom within a moment
            [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.6]];
            NSBitmapImageRep *rep = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
            [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
            gold = 0;
            for (NSInteger y = 0; y < rep.pixelsHigh; y += 2)
                for (NSInteger x = 0; x < rep.pixelsWide; x += 3) {
                    NSUInteger p[4] = {};
                    [rep getPixel:p atX:x y:y];
                    gold += p[0] > 180 && p[1] > 140 && p[2] < 140 ? 1 : 0;
                }
        }
        check(view.timer != nil && gold > 20, "scramble v4 is an animated text crawl");
        [self setStoy:NO];
        stoyStyle = ww::image::StoyStyle::Static;
        // A cell scrambled in the profile is covered all the time with its own
        // look; F9 covers the whole screen whatever the cells are set to.
        const ww::LayoutModel before = profile.layout;
        const int scrambledCell = profile.layout.cells().size() > 1 ? profile.layout.cells()[1].id : 1;
        profile.layout.setScramble(scrambledCell, "v4");
        [self updateCellMasks];
        check(!stoyOn && self.cellMasks.count == 1 &&
                  static_cast<StoyView *>(self.cellMasks.firstObject.contentView).look == ww::image::StoyStyle::Crawl &&
                  static_cast<StoyView *>(self.cellMasks.firstObject.contentView).timer != nil,
              "a cell scrambled with v4 is covered by its own crawl, without F9");
        scrambleKey(); // F9
        check(stoyOn && self.stoyWindow.visible && self.cellMasks.count == 1, "F9 covers the whole screen; the cell stays covered");
        scrambleKey(); // F9 again
        check(!stoyOn && !self.stoyWindow.visible && self.cellMasks.count == 1, "F9 again: the scrambled cell stays covered");
        profile.layout.setScramble(scrambledCell, "off");
        [self updateCellMasks];
        check(self.cellMasks.count == 0, "a cell set to off is shown again");
        profile.layout = before;
    }
    std::printf("%s\n", failures ? "SELF-TEST FAILED" : "SELF-TEST PASSED");
    std::fflush(stdout);
    [self stopAllCells];
    std::exit(failures ? 1 : 0);
}

@end

int main(int argc, char **argv)
{
    bool configCommand = false;
    std::vector<std::string> configArgs;
    std::string sendLine; // --send "stoy on": for the WonderWall that runs with this profile
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h" || (arg == "help" && i == 1)) {
            std::fputs(ww::cli::programHelp(
                           "  --control FIFO         read commands from a named pipe; the state goes to FIFO.status\n"
                           "  --keep-other-apps      do not hide the other apps while WonderWall is in front\n")
                           .c_str(),
                       stdout);
            return 0;
        }
        if (arg == "--version") {
            std::printf("WonderWall %s\n", ww::version().c_str());
            return 0;
        }
        if (arg == "--scrambled" && i + 1 < argc) {
            startScrambled = true;
            const std::string_view value = argv[++i];
            int look = -1;
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), look);
            if (parsed.ec == std::errc() && parsed.ptr == value.data() + value.size() && look >= 0 &&
                look <= ww::image::kMaxStoyLook)
                stoyStyle = static_cast<ww::image::StoyStyle>(look);
            continue;
        }
        if (arg == "--send" && i + 1 < argc) {
            sendLine = argv[++i];
            continue;
        }
        if (arg == "config") { // the rest are config words: no GUI at all
            configCommand = true;
            configArgs.assign(argv + i + 1, argv + argc);
            break;
        }
        if (arg == "--profile" && i + 1 < argc) {
            profilePath = argv[++i];
        } else if (arg == "--settings" && i + 1 < argc) {
            settingsPath = argv[++i];
        } else if (arg == "--control" && i + 1 < argc) {
            controlPath = argv[++i];
        } else if (arg == "--self-test") {
            selfTest = true;
        } else if (arg == "--keep-other-apps") {
            keepOtherApps = true;
        } else {
            std::fprintf(stderr, "usage: wonderwall --profile FILE.json [--settings FILE.json] [--control FIFO] [--keep-other-apps]\n"
                                 "       wonderwall --profile FILE.json --send \"scramble on\"   (start N, stop N, restart N, scramble on|off|toggle [static|v1 .. v4], quit)\n"
                                 "       wonderwall --profile FILE.json config COMMAND   (wonderwall config help)\n");
            return 2;
        }
    }
    if (profilePath.empty() && configCommand) {
        std::fputs(ww::cli::usage().c_str(), configArgs.empty() || configArgs[0] != "help" ? stderr : stdout);
        return configArgs.empty() || configArgs[0] != "help" ? 2 : 0;
    }
    if (profilePath.empty()) {
        std::fprintf(stderr, "usage: wonderwall --profile FILE.json [--settings FILE.json] [--control FIFO] [--keep-other-apps]\n");
        return 2;
    }
    if (settingsPath.empty()) {
        const auto slash = profilePath.find_last_of('/');
        settingsPath = (slash == std::string::npos ? std::string() : profilePath.substr(0, slash + 1)) +
                       "settings.json";
    }
    if (configCommand) {
        ww::NativeFileSystem fs;
        const ww::cli::Result result = ww::cli::config(configArgs, fs, profilePath, settingsPath);
        std::fputs(result.out.c_str(), stdout);
        std::fputs(result.err.c_str(), stderr);
        return result.exitCode;
    }
    if (!sendLine.empty()) {
        // Queued in PROFILE.commands; the running WonderWall takes it within a
        // second. Works from any terminal, also over SSH.
        const ww::Command command = ww::parseCommand(sendLine);
        if (command.kind == ww::Command::Kind::Invalid) {
            std::fprintf(stderr, "%s\n", command.error.c_str());
            return 2;
        }
        const std::string inbox = profilePath + ".commands";
        FILE *file = ww::openPrivateFile(inbox, true); // this user's own, through no link
        // Queued only if the line reached the file: a failed close (a full
        // disk) can lose it.
        const bool written = file && std::fprintf(file, "%s\n", sendLine.c_str()) >= 0;
        if (!written || std::fclose(file) != 0) {
            if (!written && file)
                (void)std::fclose(file);
            (void)std::fprintf(stderr, "cannot write %s: %s\n", inbox.c_str(), std::strerror(errno));
            return 1;
        }
        std::printf("queued in %s; a running WonderWall picks it up within a second\n", inbox.c_str());
        return 0;
    }
    // One WonderWall per user: a second start would fight the first over the
    // same windows. The lock goes with the process, also after a crash.
    {
        // The user's own temporary folder (the one $TMPDIR names in a login,
        // also from an SSH session); /tmp is shared with every user.
        char userTemp[PATH_MAX] = {};
        const size_t got = confstr(_CS_DARWIN_USER_TEMP_DIR, userTemp, sizeof userTemp);
        std::string lockDir = got > 0 && got <= sizeof userTemp ? std::string(userTemp) : std::string("/tmp");
        while (lockDir.size() > 1 && lockDir.back() == '/')
            lockDir.pop_back();
        const std::string lockPath = lockDir + "/wonderwall-" + std::to_string(getuid()) + ".lock";
        const int lockFd = ww::openLockFile(lockPath); // ours, not a link or another user's file
        if (lockFd < 0 || flock(lockFd, LOCK_EX | LOCK_NB) != 0) {
            std::fprintf(stderr, "[wonderwall] WonderWall is already running; F10 opens its Admin View, "
                                 "--send and config control it\n");
            return 3;
        }
        // lockFd stays open until the process ends
    }
    std::remove((profilePath + ".commands").c_str()); // stale commands from before this start
    loadEverything();
    loadVideoPlaces();
    buildCells();
    signal(SIGPIPE, SIG_IGN);

    if (!controlPath.empty()) {
        unlink(controlPath.c_str());
        if (mkfifo(controlPath.c_str(), 0600) == 0)
            controlFd = open(controlPath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        else
            log("cannot create control FIFO %s: %s", controlPath.c_str(), std::strerror(errno));
    }

    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        appDelegate = [[WonderWallDelegate alloc] init];
        app.delegate = appDelegate;
        [app run];
    }
    return 0;
}
