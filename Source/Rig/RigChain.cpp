#include "RigChain.h"

#include "../DSP/Cab/FactoryCabs.h"
#include "../DSP/Routing/RoutingParams.h"
#include "../Graph/DSPBlock.h"

#include <algorithm>
#include <string>

namespace kumamp::rig
{
namespace
{
    bool isDelay (BlockType t)  { return t == BlockType::TapeDelay || t == BlockType::AnalogDelay || t == BlockType::DigitalDelay || t == BlockType::ReverseDelay; }
    bool isReverb (BlockType t) { return t == BlockType::PlateReverb || t == BlockType::SpringReverb || t == BlockType::HallReverb
                                      || t == BlockType::ShimmerReverb || t == BlockType::CloudReverb; }

    void set (ParamStore& store, const char* id, float value)
    {
        if (const int p = store.findParam (id); p >= 0)
            store.setParam (p, value);
    }

    std::string filePath (const std::shared_ptr<ParamStore>& store, int slot)
    {
        if (auto* block = dynamic_cast<DSPBlock*> (store.get()))
            return block->getFilePath (slot);
        return {};
    }

    void loadFile (const std::shared_ptr<ParamStore>& store, int slot, const std::string& path)
    {
        if (auto* block = dynamic_cast<DSPBlock*> (store.get()); block != nullptr && ! path.empty())
            block->loadFile (slot, path);
    }
} // namespace

const char* channelName (int channel)
{
    static const char* const names[] { "Limpio", "Crunch", "Lead" };
    return names[std::clamp (channel, 0, kNumChannels - 1)];
}

int Rig::getNumChannels() const noexcept
{
    if (splitter != nullptr)
        return kNumChannels;
    return amps[0] != nullptr ? 1 : 0;
}

Rig find (const GridEngine& engine)
{
    Rig rig;
    const auto& model = engine.getModel();

    // The rig's splitter: three branches, each starting at an amp.
    for (const auto& node : model.getNodes())
    {
        if (node.kind != NodeKind::Split || node.numOutputs != kNumChannels || rig.splitter != nullptr)
            continue;

        std::array<std::shared_ptr<ParamStore>, kNumChannels> amps;
        for (const auto& other : model.getNodes())
            if (other.kind == NodeKind::Block && other.inputs.size() == 1 && other.inputs[0].node == node.id
                && other.inputs[0].port >= 0 && other.inputs[0].port < kNumChannels)
                if (auto store = engine.getStore (other.store); store != nullptr && store->getType() == BlockType::NamAmp)
                    amps[(size_t) other.inputs[0].port] = store;

        if (std::all_of (amps.begin(), amps.end(), [] (const auto& a) { return a != nullptr; }))
        {
            rig.splitter = engine.getStore (node.store);
            rig.amps = amps;
        }
    }

    // Every other slot: the first block of its kind, in signal order.
    std::vector<const GridNode*> nodes;
    for (const auto& node : model.getNodes())
        if (node.kind == NodeKind::Block)
            nodes.push_back (&node);
    std::stable_sort (nodes.begin(), nodes.end(), [] (const GridNode* a, const GridNode* b)
    {
        return a->column != b->column ? a->column < b->column : a->row < b->row;
    });

    for (const auto* node : nodes)
    {
        auto store = engine.getStore (node->store);
        if (store == nullptr)
            continue;
        const auto type = store->getType();
        const auto take = [&store] (std::shared_ptr<ParamStore>& slot) { if (slot == nullptr) slot = store; };

        if (type == BlockType::Wah)                    take (rig.wah);
        else if (type == BlockType::Compressor)        take (rig.comp);
        else if (type == BlockType::Overdrive)         take (rig.drive);
        else if (type == BlockType::IrLoader)          take (rig.cab);
        else if (type == BlockType::GraphicEq)         take (rig.eq);
        else if (type == BlockType::RepeatPercussion)  take (rig.repeat);
        else if (isDelay (type))                       take (rig.delay);
        else if (isReverb (type))                      take (rig.reverb);
        else if (type == BlockType::NamAmp && rig.splitter == nullptr) take (rig.amps[0]);
    }
    return rig;
}

int activeChannel (const Rig& rig)
{
    if (rig.splitter == nullptr)
        return 0;
    int best = 0;
    for (int c = 1; c < kNumChannels; ++c)
        if (rig.splitter->getParam (SplitterParam::branchLevel (c)) > rig.splitter->getParam (SplitterParam::branchLevel (best)))
            best = c;
    return best;
}

void selectChannel (const Rig& rig, int channel)
{
    if (rig.splitter == nullptr)
        return;
    channel = std::clamp (channel, 0, kNumChannels - 1);
    for (int c = 0; c < kNumChannels; ++c)
    {
        rig.splitter->setParam (SplitterParam::branchLevel (c), c == channel ? 1.0f : 0.0f);
        if (rig.amps[(size_t) c] != nullptr)
            rig.amps[(size_t) c]->setBypassed (c != channel);
    }
}

bool build (GridEngine& engine, juce::String* error)
{
    // What carries over from the current grid.
    const auto previous = find (engine);
    const auto previousAmp = previous.amps[(size_t) activeChannel (previous)];
    const auto previousCab = previous.cab;

    auto wah    = engine.createStore (BlockType::Wah, "Wah");
    auto comp   = engine.createStore (BlockType::Compressor, "Comp");
    auto drive  = engine.createStore (BlockType::Overdrive, "Drive");
    auto split  = engine.createStore (BlockType::Splitter, "Canales");
    auto mix    = engine.createStore (BlockType::Mixer, "Mezcla");
    std::array<std::shared_ptr<ParamStore>, kNumChannels> amps;
    for (int c = 0; c < kNumChannels; ++c)
        amps[(size_t) c] = engine.createStore (BlockType::NamAmp, channelName (c));
    auto cab    = engine.createStore (BlockType::IrLoader, "Cab");
    auto eq     = engine.createStore (BlockType::GraphicEq, "EQ");
    auto repeat = engine.createStore (BlockType::RepeatPercussion, "Repeat");
    auto delay  = engine.createStore (BlockType::AnalogDelay, "Delay");
    auto reverb = engine.createStore (BlockType::PlateReverb, "Reverb");

    GridModel m;
    NodeId last = m.addNode (NodeKind::Input);
    const auto chain = [&] (const std::shared_ptr<ParamStore>& store)
    {
        const NodeId node = m.addNode (NodeKind::Block, store->getId());
        m.connect ({ last, 0 }, node);
        last = node;
    };
    chain (wah);
    chain (comp);
    chain (drive);

    const NodeId splitNode = m.addNode (NodeKind::Split, split->getId(), 0, 0, kNumChannels);
    m.connect ({ last, 0 }, splitNode);
    const NodeId mixNode = m.addNode (NodeKind::Mix, mix->getId());
    for (int c = 0; c < kNumChannels; ++c)
    {
        const NodeId amp = m.addNode (NodeKind::Block, amps[(size_t) c]->getId());
        m.connect ({ splitNode, c }, amp);
        m.connect ({ amp, 0 }, mixNode);
    }
    last = mixNode;

    chain (cab);
    chain (eq);
    chain (repeat);
    chain (delay);
    chain (reverb);
    m.connect ({ last, 0 }, m.addNode (NodeKind::Output));

    if (! engine.commitModelUndoable (std::move (m), error))
        return false;

    // Starting point: everything around the amp dialled in but off, except the cab and EQ.
    wah->setBypassed (true);
    comp->setBypassed (true);
    set (*comp, "threshold", -24.0f);
    set (*comp, "ratio", 3.0f);
    drive->setBypassed (true);
    set (*drive, "drive", 20.0f);
    set (*drive, "level", 4.0f);
    repeat->setBypassed (true);
    delay->setBypassed (true);
    set (*delay, "time", 420.0f);
    set (*delay, "feedback", 30.0f);
    set (*delay, "mix", 22.0f);
    set (*reverb, "mix", 14.0f);
    set (*amps[1], "input", 6.0f);
    set (*amps[2], "input", 12.0f);

    if (previousAmp != nullptr)
    {
        for (int p = 0; p < previousAmp->getNumParams(); ++p)
            amps[0]->setParam (p, previousAmp->getParam (p));
        loadFile (amps[0], 0, filePath (previousAmp, 0));
    }

    if (previousCab != nullptr && ! filePath (previousCab, 0).empty())
    {
        for (int p = 0; p < previousCab->getNumParams(); ++p)
            cab->setParam (p, previousCab->getParam (p));
        loadFile (cab, 0, filePath (previousCab, 0));
        loadFile (cab, 1, filePath (previousCab, 1));
    }
    else
    {
        loadFile (cab, 0, cabs::pathFor ("4x12-moderno", "din-centro"));
        loadFile (cab, 1, cabs::pathFor ("4x12-moderno", "condensador"));
    }

    const Rig rig = find (engine);
    const auto scene = [&] (int index, const char* name, int channel, bool delayOn, float reverbMix)
    {
        selectChannel (rig, channel);
        delay->setBypassed (! delayOn);
        set (*reverb, "mix", reverbMix);
        engine.setSceneName (index, name);
        engine.storeScene (index);
    };
    scene (0, "Limpio", 0, false, 14.0f);
    scene (1, "Crunch", 1, false, 14.0f);
    scene (2, "Lead", 2, true, 18.0f);
    scene (3, "Lead + espacio", 2, true, 32.0f);

    // Back to scene A's values.
    selectChannel (rig, 0);
    delay->setBypassed (true);
    set (*reverb, "mix", 14.0f);
    return true;
}
} // namespace kumamp::rig
