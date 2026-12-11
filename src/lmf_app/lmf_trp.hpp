/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

struct TRPInformation;

namespace oai::lmf::app {

// Values retain the TS 38.455 encoding and units until assistance conversion.
// No generated ASN.1 pointers may escape into the cache.
struct TrpLocationUncertainty {
  long horizontal_uncertainty;
  long horizontal_confidence;
  long vertical_uncertainty;
  long vertical_confidence;
};

struct TrpCartesianLocation {
  long xYZunit;
  long xvalue;
  long yvalue;
  long zvalue;
  TrpLocationUncertainty uncertainty;
};

struct TrpGeodeticLocation {
  long angular_units;
  long height_units;
  long delta_latitude;
  long delta_longitude;
  long delta_height;
  TrpLocationUncertainty uncertainty;
};

struct TrpGeographicPosition {
  bool high_accuracy;
  long latitude_sign;
  long latitude;
  long longitude;
  long altitude_direction;
  long altitude;
  long uncertainty_semi_major;
  long uncertainty_semi_minor;
  long orientation;
  long uncertainty_altitude;
  long horizontal_confidence;
  long vertical_confidence;
};

struct TrpQclSsb {
  long pci;
  std::optional<long> ssb_index;
};

struct TrpQclPrs {
  long resource_set_id;
  std::optional<long> resource_id;
};

struct TrpPrsResource {
  long id;
  long sequence_id;
  long re_offset;
  long slot_offset;
  long symbol_offset;
  std::variant<std::monostate, TrpQclSsb, TrpQclPrs> qcl;
};

struct TrpPrsMuting {
  std::optional<std::vector<bool>> option1;
  std::optional<long> bit_repetition_factor;
  std::optional<std::vector<bool>> option2;
};

struct TrpPrsResourceSet {
  long id;
  long subcarrier_spacing;
  long bandwidth;
  long start_prb;
  long point_a;
  long comb_size;
  long cyclic_prefix;
  long periodicity;
  long slot_offset;
  long repetition_factor;
  long time_gap;
  long number_of_symbols;
  long transmit_power;
  std::optional<TrpPrsMuting> muting;
  std::vector<TrpPrsResource> resources;
};

class Trp {
 public:
  long id = 0;
  std::chrono::system_clock::time_point received_at{};
  std::optional<std::array<uint8_t, 3>> plmn_identity;
  std::optional<uint64_t> nr_cell_identity;
  std::optional<long> pci;
  // The inspected RAN reports Point A here, rather than LPP's CD-SSB ARFCN.
  std::optional<long> reported_arfcn;
  std::optional<std::vector<TrpPrsResourceSet>> prs;
  std::optional<std::array<uint8_t, 8>> sfn_initialization_time;
  std::optional<long> relativeCoordinateID;
  std::optional<TrpCartesianLocation> relativeCartesianLocation;
  std::optional<TrpGeodeticLocation> relative_geodetic_location;
  std::optional<TrpGeographicPosition> reference_position;
  std::optional<TrpGeographicPosition> direct_position;
  bool has_unmapped_extensions = false;
  std::vector<int> unhandled_information_types;
};

// Validates the TS 38.455 TRP information and owns the extracted fields.
Trp parse_trp_information(const TRPInformation& information);

// Unsupported SFN/SSB/spatial requests fail the entire OAI RAN request.
std::vector<long> trp_information_request_types(bool include_prs);

}  // namespace oai::lmf::app
