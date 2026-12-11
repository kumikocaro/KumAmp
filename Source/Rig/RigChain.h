#pragma once

#include "../Engine/GridEngine.h"

#include <array>
#include <memory>

namespace kumamp::rig
{
/**
    The RIG view's fixed chain, built on the grid itself (same engine, same presets):

      IN -> Wah -> Comp -> Drive -> Split [ Limpio | Crunch | Lead ] -> Mix -> Cab -> EQ
         -> Repeat -> Delay -> Reverb -> OUT

    The three channels are three NAM amps in parallel. Only the chosen one hears the
    guitar (its splitter branch at 1, the others at 0 and bypassed, so they cost no CPU);
    the branch gains ramp and the bypass crossfades, so switching does not click.
    Scenes A-D are stored as Limpio / Crunch / Lead / Lead + espacio, so the scene
    footswitches (MIDI CC) change channel too.

    find() also works on any other grid: each slot is the first block of its kind, and
    a chain with a single amp is a rig with one channel.
*/
inline constexpr int kNumChannels = 3;
const char* channelName (int channel);

struct Rig
{
    std::shared_ptr<ParamStore> wah, comp, drive, cab, eq, repeat, delay, reverb;
    std::shared_ptr<ParamStore> splitter;                       // null: a single amp
    std::array<std::shared_ptr<ParamStore>, kNumChannels> amps; // [0] alone without a splitter

    bool hasChannels() const noexcept { return splitter != nullptr; }
    int getNumChannels() const noexcept;
};

Rig find (const GridEngine& engine);

/** Replaces the grid with the rig chain (undoable). The amp and cab of the current grid
    carry over: the amp's model and settings into Limpio, the cab's IRs into the cab. */
bool build (GridEngine& engine, juce::String* error = nullptr);

int activeChannel (const Rig& rig);
void selectChannel (const Rig& rig, int channel);
} // namespace kumamp::rig
