/* SPDX-License-Identifier: LicenseRef-CSSL-1.0 */
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "../lmf_app/lmf_trp.hpp"

struct NRPPA_PDU;
namespace oai::lmf::app {

struct AssistanceTiming {
  long sfn_offset;
  long subframe_offset;
  long expected_rstd;
  long uncertainty;
};

struct AssistanceTrp {
  uint64_t gnb_id;
  Trp trp;
  long dl_prs_id;
  AssistanceTiming timing;
  // Geodetic offsets in TS 37.355 RelativeLocation units, relative to
  // reference.
  TrpGeodeticLocation location;
  std::optional<long> power_dbm;
  std::optional<long> qcl_ssb_type;
};

struct PositioningAssistance {
  TrpGeographicPosition reference;
  long reference_dl_prs_id;
  long value_tag;
  int periodicity_ms;
  std::vector<AssistanceTrp> trps;
};

struct EncodedPosSib {
  int subtype;  // 1 = posSibType6-1; 2 = posSibType6-2.
  std::vector<uint8_t> payload;
  std::vector<uint8_t> wrapped;
};

std::vector<EncodedPosSib> encode_positioning_assistance(
    const PositioningAssistance& input);

struct FreeAssistanceControl {
  void operator()(NRPPA_PDU* p) const;
};
using AssistanceControl = std::unique_ptr<NRPPA_PDU, FreeAssistanceControl>;

// TS 38.455 clauses 8.4.1 and 9.1.3.1. A class-2, non-UE-associated procedure.
AssistanceControl make_assistance_control(
    long transaction_id, bool start, int periodicity_ms,
    const std::vector<EncodedPosSib>& sibs);
std::vector<uint8_t> encode_assistance_control(const NRPPA_PDU& pdu);

}  // namespace oai::lmf::app
