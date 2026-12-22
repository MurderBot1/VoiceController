// The local parser for spoken screen recording / screenshot commands.
#include <string>

#include "core/stop_command.h"
#include "test.h"
#include "tools/capture_command.h"

using vc::tools::capture::Command;
using vc::tools::capture::parse_command;
using Kind = vc::tools::capture::Command::Kind;

static std::string arg(const Command& c, const char* key) {
    if (!c.args.contains(key)) return "-";
    return c.args[key].is_string() ? c.args[key].get<std::string>() : c.args[key].dump();
}

TEST(capture_parse_record) {
    for (const char* t : {"Screen record.", "screenrecord", "Start screen recording", "record my screen", "Please record the screen",
                          "can you start recording", "make a screen recording", "Screen record the whole screen, please."}) {
        const auto c = parse_command(t);
        CHECK(c.kind == Kind::Record);
        CHECK(c.then.empty());
    }
    auto c = parse_command("record my screen for 30 seconds");
    CHECK(c.kind == Kind::Record && arg(c, "duration_seconds") == "30");
    CHECK(arg(parse_command("screen record for one and a half minutes"), "duration_seconds") == "90");
    CHECK(arg(parse_command("Screen record for half a minute"), "duration_seconds") == "30");
    CHECK(arg(parse_command("screen record for twenty five seconds"), "duration_seconds") == "25");
    CHECK(arg(parse_command("record a 45-second video of my screen"), "duration_seconds") == "45");
    CHECK(arg(parse_command("screen record for 1 minute and 10 seconds"), "duration_seconds") == "70");

    CHECK(arg(parse_command("screen record monitor 2"), "monitor") == "2");
    CHECK(arg(parse_command("record the second monitor"), "monitor") == "2");
    CHECK(arg(parse_command("screen record my left screen"), "monitor") == "left");
    CHECK(arg(parse_command("record the other display"), "monitor") == "other");
    CHECK(arg(parse_command("screen record this window"), "target") == "window");
    CHECK(arg(parse_command("screen record this window"), "window") == "-");
    CHECK(arg(parse_command("screen record the Chrome window"), "window") == "chrome");
    CHECK(arg(parse_command("record the visual studio code window for 10 seconds"), "window") == "visual studio code");
    CHECK(arg(parse_command("screen record a region"), "target") == "region");
    CHECK(arg(parse_command("record part of my screen"), "target") == "region");

    CHECK(arg(parse_command("screen record"), "microphone") == "-");  // off unless asked for
    CHECK(arg(parse_command("screen record with my mic"), "microphone") == "true");
    CHECK(arg(parse_command("screen record with microphone and system audio"), "microphone") == "true");
    CHECK(arg(parse_command("screen record with microphone and system audio"), "system_audio") == "true");
    CHECK(arg(parse_command("screen record without sound"), "system_audio") == "false");
    CHECK(arg(parse_command("screen record with no audio"), "system_audio") == "false");
}

TEST(capture_parse_then_do) {
    auto c = parse_command("Screen record then do open Notepad and type hello.");
    CHECK(c.kind == Kind::Record);
    CHECK(c.then == "open Notepad and type hello.");
    CHECK(parse_command("screen record, and then open the calculator").then == "open the calculator");
    CHECK(parse_command("Screen record. Then, turn the volume down").then == "turn the volume down");
    CHECK(parse_command("record my screen then do the following: open Chrome").then == "open Chrome");
    CHECK(parse_command("screen record after that mute").then == "mute");
    CHECK(parse_command("screen record while you open Spotify").then == "open Spotify");
    c = parse_command("screen record the chrome window then scroll down then stop recording");
    CHECK(c.kind == Kind::Record && c.then == "scroll down" && arg(c, "window") == "chrome");
    CHECK(parse_command("screen record chrome then refresh the page").args["window"] == "chrome");
    c = parse_command("screen record for 30 seconds then stop");
    CHECK(c.kind == Kind::Record && c.then.empty() && arg(c, "duration_seconds") == "30");
    c = parse_command("screenshot then do open paint and paste it");
    CHECK(c.kind == Kind::Screenshot && c.then == "open paint and paste it");
}

TEST(capture_parse_screenshot) {
    for (const char* t : {"Screenshot.", "take a screenshot", "Take a screen shot", "screen grab", "capture the screen",
                          "grab a screenshot please", "take a picture of my screen"})
        CHECK(parse_command(t).kind == Kind::Screenshot);
    CHECK(arg(parse_command("take a screenshot and copy it to the clipboard"), "copy_to_clipboard") == "true");
    CHECK(arg(parse_command("screenshot to clipboard"), "copy_to_clipboard") == "true");
    CHECK(arg(parse_command("screenshot"), "copy_to_clipboard") == "-");
    CHECK(arg(parse_command("screenshot monitor two"), "monitor") == "2");
    CHECK(arg(parse_command("screenshot this window"), "target") == "window");
    CHECK(arg(parse_command("snip a region"), "target") == "region");
    CHECK(arg(parse_command("take a screenshot of the discord window"), "window") == "discord");
}

// Anything else is for the AI: teaching, files, and requests with more in them than the parser understands.
TEST(capture_parse_leaves_other_requests_alone) {
    for (const char* t : {"", "record what I do", "record my voice", "open my screenshots folder", "delete the last screenshot",
                          "screenshot the error and email it to Sam", "what's on my screen?", "record a note saying hello",
                          "capture this idea", "start a timer", "set a timer then take a screenshot", "stop the music",
                          "stop watching", "open the last document", "snip the video down", "how do I screen record",
                          "take a screenshot in 5 seconds", "record", "open the recording studio"})
        CHECK(parse_command(t).kind == Kind::None);
}

TEST(capture_parse_stop_and_open) {
    for (const char* t : {"Stop recording.", "stop the recording", "stop screen recording", "please end the recording",
                          "finish recording now", "Stop the screen record", "done recording"})
        CHECK(parse_command(t).kind == Kind::Stop);
    CHECK(parse_command("stop").kind == Kind::None);  // a bare "stop" is the assistant's stop command
    CHECK(!vc::core::is_stop_command("stop recording"));
    CHECK(vc::core::is_stop_everything("Stop everything."));
    CHECK(!vc::core::is_stop_everything("stop"));

    CHECK(parse_command("open the last screenshot").args["kind"] == "screenshot");
    CHECK(parse_command("play my last recording").args["kind"] == "recording");
    CHECK(parse_command("show me the latest capture").args["kind"] == "any");
    CHECK(parse_command("open that screen recording").kind == Kind::OpenLast);
}
