#pragma once

#include "midi_types.hpp"
#include "types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ethdaw {

class SmfIO {
public:
    static Result readFile(const std::string& path, SmfFile& out);
    static Result writeFile(const std::string& path, const SmfFile& smf);

    static Result decodeBytes(const std::vector<uint8_t>& data, SmfFile& out);
    static Result encodeBytes(const SmfFile& smf, std::vector<uint8_t>& out);

    // Extract TempoMap (tempo, time signature, key signature) across all tracks
    static TempoMap extractTempoMap(const SmfFile& smf);

    // Extract single MIDI channel (1..16) into a MidiDocument
    static MidiDocument extractChannel(const SmfFile& smf, uint8_t channel_1_to_16);

    // Update a single MIDI channel (1..16) inside an existing SmfFile without touching other channels or meta events
    static void mergeChannelIntoSmf(SmfFile& smf, const MidiDocument& doc);

    // Build a standalone Format 1 SmfFile from a single MidiDocument
    static SmfFile buildSmfFromDocument(const MidiDocument& doc);

    // Surgically save a single channel MidiDocument into an existing SMF (preserving other CHs/meta)
    // or create a new Format 1 SMF if the file does not exist yet.
    static Result saveChannelToFile(const std::string& path, const MidiDocument& doc);
};

} // namespace ethdaw
