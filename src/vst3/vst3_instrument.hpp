#pragma once

#include "engine/instrument.hpp"
#include "vst3/vst3_abi.hpp"
#include "vst3/vst3_scanner.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ethdaw {

// Full binary-ABI VST3 Instrument host wrapper implementing IInstrument.
// Supports Linux (.so inside .vst3 bundle) and Windows (.vst3 DLL).
class Vst3Instrument : public IInstrument {
public:
    Vst3Instrument();
    ~Vst3Instrument() override;

    Vst3Instrument(const Vst3Instrument&) = delete;
    Vst3Instrument& operator=(const Vst3Instrument&) = delete;

    // Load a .vst3 bundle or binary. If class_id_hex is empty, selects the first Audio Module Class.
    Result load(const std::string& bundle_or_binary_path, const std::string& class_id_hex = "");
    void unload();
    bool isLoaded() const { return loaded_; }

    const Vst3PluginInfo& pluginInfo() const { return info_; }

    // IInstrument overrides
    std::string name() const override { return info_.name.empty() ? "VST3 Instrument" : info_.name; }
    std::string pluginPath() const override { return info_.bundle_path; }
    bool isVst3() const override { return true; }
    uint32_t outputChannels() const override { return output_channels_; }

    void prepare(uint32_t sample_rate, uint32_t max_block_size) override;
    void setOfflineMode(bool offline) override;
    void setTransportInfo(const ProcessTransportInfo& info) override;
    void reset() override;
    void allNotesOff() override;

    std::vector<InstrumentParamInfo> getParameters() const override;
    double getParameterNormalized(uint32_t param_id) const override;
    bool setParameterNormalized(uint32_t param_id, double value_0_to_1) override;
    std::string formatParameterValue(uint32_t param_id, double value_0_to_1) const override;
    std::string channelBankPatchLabel(int channel) const override;

    Result saveState(std::vector<uint8_t>& out_bytes) const override;
    Result loadState(const std::vector<uint8_t>& bytes) override;

    Result saveStateToFile(const std::string& state_path) const;
    Result loadStateFromFile(const std::string& state_path);

    void processBlock(const std::vector<ScheduledMidiEvent>& events,
                      AudioBuffer& out_buffer,
                      uint32_t num_frames) override;

    // FX-insert mode: must be called before load(). The plugin is then
    // loaded with an active audio input bus and negotiates arrangements.
    void setFxMode(uint32_t requested_input_channels) {
        fx_mode_ = true;
        fx_requested_in_ = std::max(1u, std::min(8u, requested_input_channels));
    }
    bool isFxMode() const { return fx_mode_; }
    uint32_t fxInputChannels() const { return fx_input_channels_; }
    void processBlockFx(const std::vector<ScheduledMidiEvent>& events,
                        AudioBuffer& in_buffer,
                        AudioBuffer& out_buffer,
                        uint32_t num_frames) override;

    // Native GUI hook for Step 7 (returns addRef'd IPlugView* or nullptr if plugin has no editor view)
    vst3::IPlugView* createPlugView();
    vst3::IEditController* editController() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    Vst3PluginInfo info_;
    bool loaded_ = false;
    uint32_t sample_rate_ = 48000;
    uint32_t max_block_size_ = 512;
    uint32_t output_channels_ = 2;
    bool fx_mode_ = false;
    uint32_t fx_requested_in_ = 2;
    uint32_t fx_input_channels_ = 0; // negotiated at load (0 = passthrough)
    bool offline_mode_ = false;
    ProcessTransportInfo transport_{};

    void reconfigureProcessing();
    void processBlockImpl(const std::vector<ScheduledMidiEvent>& events,
                          AudioBuffer& out_buffer,
                          uint32_t num_frames,
                          const AudioBuffer* in_buffer);
};

} // namespace ethdaw
