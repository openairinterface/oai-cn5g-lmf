/* SPDX-License-Identifier: LicenseRef-CSSL-1.0 */
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>

#include "../lpp/AssistanceDataSIBelement-r15.h"
#include "../lpp/DL-PRS-MutingOption1-r16.h"
#include "../lpp/DL-PRS-MutingOption2-r16.h"
#include "../lpp/DL-PRS-QCL-Info-r16.h"
#include "../lpp/EllipsoidPointWithAltitudeAndUncertaintyEllipsoid.h"
#include "../lpp/HighAccuracyEllipsoidPointWithAltitudeAndUncertaintyEllipsoid-r15.h"
#include "../lpp/NCGI-r15.h"
#include "../lpp/NR-DL-PRS-AssistanceData-r16.h"
#include "../lpp/NR-DL-PRS-AssistanceDataPerFreq-r16.h"
#include "../lpp/NR-DL-PRS-AssistanceDataPerTRP-r16.h"
#include "../lpp/NR-DL-PRS-Resource-r16.h"
#include "../lpp/NR-DL-PRS-ResourceSet-r16.h"
#include "../lpp/NR-TRP-LocationInfoPerFreqLayer-r16.h"
#include "../lpp/NR-UEB-TRP-LocationData-r16.h"
#include "../lpp/ReferencePoint-r16.h"
#include "../lpp/RelativeLocation-r16.h"
#include "../lpp/TRP-LocationInfoElement-r16.h"
#include "../lpp/per_encoder.h"
#include "positioning_assistance.hpp"

namespace oai::lmf::app {
namespace {
void range(long value, long low, long high, const char* field) {
  if (value < low || value > high)
    throw std::invalid_argument(std::string(field) + " out of range");
}
template<typename T>
T* allocate() {
  auto* p = static_cast<T*>(std::calloc(1, sizeof(T)));
  if (!p) throw std::bad_alloc();
  return p;
}
long* number(long n) {
  auto* p = allocate<long>();
  *p      = n;
  return p;
}
template<typename List, typename T>
void append(List& list, T* p) {
  if (ASN_SEQUENCE_ADD(&list, p)) {
    std::free(p);
    throw std::bad_alloc();
  }
}
struct FreeAsn {
  const asn_TYPE_descriptor_t* type;
  template<typename T>
  void operator()(T* p) const {
    type->op->free_struct(type, p, ASFM_FREE_EVERYTHING);
  }
};
template<typename T>
auto root(const asn_TYPE_descriptor_t& td) {
  return std::unique_ptr<T, FreeAsn>(allocate<T>(), FreeAsn{&td});
}
std::vector<uint8_t> encode(const asn_TYPE_descriptor_t& td, const void* p) {
  char error[512]{};
  size_t size = sizeof(error);
  if (asn_check_constraints(&td, p, error, &size))
    throw std::invalid_argument(std::string("LPP constraint: ") + error);
  void* buffer = nullptr;
  auto length  = uper_encode_to_new_buffer(&td, nullptr, p, &buffer);
  std::unique_ptr<void, decltype(&std::free)> owner(buffer, &std::free);
  if (length <= 0)
    throw std::runtime_error(std::string("UPER encoding failed: ") + td.name);
  auto* first = static_cast<uint8_t*>(buffer);
  return {first, first + length};
}

// Select named generated CHOICE members rather than assuming equal enum indices
// between NRPPa periodicity and LPP's SCS-specific periodicity choices.
struct Choice {
  const asn_TYPE_descriptor_t* td;
  void* object;
};
Choice select(Choice choice, const std::string& name) {
  for (unsigned i = 0; i < choice.td->elements_count; ++i) {
    const auto& member = choice.td->elements[i];
    if (name != member.name) continue;
    if (CHOICE_variant_set_presence(choice.td, choice.object, i + 1))
      throw std::runtime_error("cannot select LPP CHOICE");
    auto* address = static_cast<char*>(choice.object) + member.memb_offset;
    if (member.flags & ATF_POINTER) {
      size_t size =
          member.type->op == &asn_OP_CHOICE ?
              static_cast<const asn_CHOICE_specifics_t*>(member.type->specifics)
                  ->struct_size :
              static_cast<const asn_SEQUENCE_specifics_t*>(
                  member.type->specifics)
                  ->struct_size;
      auto* value = std::calloc(1, size);
      if (!value) throw std::bad_alloc();
      *reinterpret_cast<void**>(address) = value;
      return {member.type, value};
    }
    return {member.type, address};
  }
  throw std::invalid_argument("LPP Release 16 cannot represent CHOICE " + name);
}

void identity(const Trp& trp, long*& pci, NCGI_r15_t*& cgi) {
  if (trp.pci) {
    range(*trp.pci, 0, 1007, "PCI");
    pci = number(*trp.pci);
  }
  if (!trp.plmn_identity || !trp.nr_cell_identity)
    throw std::invalid_argument("TRP NCGI is required");
  range(*trp.nr_cell_identity, 0, 0xfffffffffLL, "NCI");
  cgi             = allocate<NCGI_r15_t>();
  const auto& b   = *trp.plmn_identity;
  const int mcc[] = {b[0] & 15, b[0] >> 4, b[1] & 15};
  const int mnc[] = {b[2] & 15, b[2] >> 4, b[1] >> 4};
  for (int digit : mcc) {
    range(digit, 0, 9, "MCC digit");
    append(cgi->mcc_r15.list, number(digit));
  }
  for (int i = 0; i < (mnc[2] == 15 ? 2 : 3); ++i) {
    range(mnc[i], 0, 9, "MNC digit");
    append(cgi->mnc_r15.list, number(mnc[i]));
  }
  auto& nci = cgi->nr_cellidentity_r15;
  nci.buf   = static_cast<uint8_t*>(std::calloc(5, 1));
  if (!nci.buf) throw std::bad_alloc();
  nci.size             = 5;
  nci.bits_unused      = 4;
  const uint64_t value = *trp.nr_cell_identity << 4;
  for (int i = 0; i < 5; ++i) nci.buf[i] = value >> (32 - 8 * i);
}

void pattern(NR_MutingPattern_r16_t& out, const std::vector<bool>& bits) {
  const auto& td = asn_DEF_NR_MutingPattern_r16;
  auto selected =
      select({&td, &out}, "po" + std::to_string(bits.size()) + "-r16");
  auto& value       = *static_cast<BIT_STRING_t*>(selected.object);
  value.size        = (bits.size() + 7) / 8;
  value.bits_unused = value.size * 8 - bits.size();
  value.buf         = static_cast<uint8_t*>(std::calloc(value.size, 1));
  if (!value.buf) throw std::bad_alloc();
  for (size_t i = 0; i < bits.size(); ++i)
    if (bits[i]) value.buf[i / 8] |= 1 << (7 - i % 8);
}
void resource_set(
    NR_DL_PRS_ResourceSet_r16_t& out, const TrpPrsResourceSet& in,
    const AssistanceTrp& trp) {
  range(in.id, 0, 7, "PRS set ID");
  range(in.subcarrier_spacing, 0, 3, "PRS SCS");
  range(in.comb_size, 0, 3, "PRS comb");
  range(in.repetition_factor, 0, 6, "PRS repetition");
  range(in.time_gap, 0, 5, "PRS time gap");
  range(in.number_of_symbols, 0, 3, "PRS symbols");
  if (in.resources.empty() || in.resources.size() > 64)
    throw std::invalid_argument("PRS resource count must be 1..64");
  out.nr_DL_PRS_ResourceSetID_r16 = in.id;
  const int periods[]             = {4,    5,    8,     10,    16,    20,   32,
                                     40,   64,   80,    160,   320,   640,  1280,
                                     2560, 5120, 10240, 20480, 40960, 81920};
  range(in.periodicity, 0, 19, "PRS periodicity");
  range(in.slot_offset, 0, periods[in.periodicity] - 1, "PRS set slot offset");
  auto scs = select(
      {&asn_DEF_NR_DL_PRS_Periodicity_and_ResourceSetSlotOffset_r16,
       &out.dl_PRS_Periodicity_and_ResourceSetSlotOffset_r16},
      "scs" + std::to_string(15 << in.subcarrier_spacing) + "-r16");
  auto offset =
      select(scs, "n" + std::to_string(periods[in.periodicity]) + "-r16");
  *static_cast<long*>(offset.object) = in.slot_offset;
  if (in.repetition_factor != 0) {
    out.dl_PRS_ResourceRepetitionFactor_r16 = number(in.repetition_factor - 1);
    out.dl_PRS_ResourceTimeGap_r16          = number(in.time_gap);
  }
  out.dl_PRS_NumSymbols_r16    = in.number_of_symbols;
  out.dl_PRS_ResourcePower_r16 = trp.power_dbm.value_or(in.transmit_power);
  if (in.muting) {
    if (in.muting->option1) {
      out.dl_PRS_MutingOption1_r16 = allocate<DL_PRS_MutingOption1_r16_t>();
      auto& m                      = *out.dl_PRS_MutingOption1_r16;
      pattern(m.nr_option1_muting_r16, *in.muting->option1);
      if (in.muting->bit_repetition_factor) {
        range(*in.muting->bit_repetition_factor, 0, 3, "muting repetition");
        m.dl_prs_MutingBitRepetitionFactor_r16 =
            number(*in.muting->bit_repetition_factor);
      }
    }
    if (in.muting->option2) {
      out.dl_PRS_MutingOption2_r16 = allocate<DL_PRS_MutingOption2_r16_t>();
      pattern(
          out.dl_PRS_MutingOption2_r16->nr_option2_muting_r16,
          *in.muting->option2);
    }
  }
  std::set<long> ids;
  for (const auto& r : in.resources) {
    if (!ids.insert(r.id).second)
      throw std::invalid_argument("duplicate PRS resource ID");
    auto* p = allocate<NR_DL_PRS_Resource_r16_t>();
    append(out.dl_PRS_ResourceList_r16.list, p);
    p->nr_DL_PRS_ResourceID_r16        = r.id;
    p->dl_PRS_SequenceID_r16           = r.sequence_id;
    p->dl_PRS_ResourceSlotOffset_r16   = r.slot_offset;
    p->dl_PRS_ResourceSymbolOffset_r16 = r.symbol_offset;
    const int comb[]                   = {2, 4, 6, 12};
    auto& desc = *asn_DEF_NR_DL_PRS_Resource_r16.elements[2].type;
    auto re    = select(
        {&desc, &p->dl_PRS_CombSizeN_AndReOffset_r16},
        "n" + std::to_string(comb[in.comb_size]) + "-r16");
    *static_cast<long*>(re.object) = r.re_offset;
    if (std::holds_alternative<TrpQclPrs>(r.qcl)) {
      const auto& q = std::get<TrpQclPrs>(r.qcl);
      if (!q.resource_id)
        throw std::invalid_argument("LPP QCL requires PRS resource ID");
      p->dl_PRS_QCL_Info_r16 = allocate<DL_PRS_QCL_Info_r16_t>();
      auto selected          = select(
          {&asn_DEF_DL_PRS_QCL_Info_r16, p->dl_PRS_QCL_Info_r16}, "dl-PRS-r16");
      auto* qcl =
          static_cast<DL_PRS_QCL_Info_r16::DL_PRS_QCL_Info_r16_u::
                          DL_PRS_QCL_Info_r16__dl_PRS_r16*>(selected.object);
      qcl->qcl_DL_PRS_ResourceID_r16    = *q.resource_id;
      qcl->qcl_DL_PRS_ResourceSetID_r16 = q.resource_set_id;
    } else if (std::holds_alternative<TrpQclSsb>(r.qcl)) {
      const auto& q = std::get<TrpQclSsb>(r.qcl);
      if (!q.ssb_index || !trp.qcl_ssb_type)
        throw std::invalid_argument(
            "LPP SSB QCL requires SSB index and configured rs-Type");
      range(*trp.qcl_ssb_type, 0, 2, "QCL rs-Type");
      p->dl_PRS_QCL_Info_r16 = allocate<DL_PRS_QCL_Info_r16_t>();
      auto selected          = select(
          {&asn_DEF_DL_PRS_QCL_Info_r16, p->dl_PRS_QCL_Info_r16}, "ssb-r16");
      auto* qcl =
          static_cast<DL_PRS_QCL_Info_r16::DL_PRS_QCL_Info_r16_u::
                          DL_PRS_QCL_Info_r16__ssb_r16*>(selected.object);
      qcl->pci_r16       = q.pci;
      qcl->ssb_Index_r16 = *q.ssb_index;
      qcl->rs_Type_r16   = *trp.qcl_ssb_type;
    }
  }
}
void reference_point(
    ReferencePoint_r16_t& out, const TrpGeographicPosition& in) {
  auto& geo = out.referencePointGeographicLocation_r16;
  if (in.high_accuracy) {
    geo.present =
        ReferencePoint_r16__referencePointGeographicLocation_r16_PR_ha_location3D_r16;
    auto* p = geo.choice.ha_location3D_r16 = allocate<
        HighAccuracyEllipsoidPointWithAltitudeAndUncertaintyEllipsoid_r15_t>();
    p->degreesLatitude_r15      = in.latitude;
    p->degreesLongitude_r15     = in.longitude;
    p->altitude_r15             = in.altitude;
    p->uncertaintySemiMajor_r15 = in.uncertainty_semi_major;
    p->uncertaintySemiMinor_r15 = in.uncertainty_semi_minor;
    p->orientationMajorAxis_r15 = in.orientation;
    p->uncertaintyAltitude_r15  = in.uncertainty_altitude;
    p->horizontalConfidence_r15 = in.horizontal_confidence;
    p->verticalConfidence_r15   = in.vertical_confidence;
  } else {
    if (in.horizontal_confidence != in.vertical_confidence)
      throw std::invalid_argument(
          "standard geographic reference needs a common confidence");
    geo.present =
        ReferencePoint_r16__referencePointGeographicLocation_r16_PR_location3D_r16;
    auto* p = geo.choice.location3D_r16 =
        allocate<EllipsoidPointWithAltitudeAndUncertaintyEllipsoid_t>();
    p->latitudeSign         = in.latitude_sign;
    p->degreesLatitude      = in.latitude;
    p->degreesLongitude     = in.longitude;
    p->altitudeDirection    = in.altitude_direction;
    p->altitude             = in.altitude;
    p->uncertaintySemiMajor = in.uncertainty_semi_major;
    p->uncertaintySemiMinor = in.uncertainty_semi_minor;
    p->orientationMajorAxis = in.orientation;
    p->uncertaintyAltitude  = in.uncertainty_altitude;
    p->confidence           = in.horizontal_confidence;
  }
}
EncodedPosSib wrap(int type, std::vector<uint8_t> bytes, long tag) {
  auto sib = root<AssistanceDataSIBelement_r15_t>(
      asn_DEF_AssistanceDataSIBelement_r15);
  sib->valueTag_r15 = number(tag);
  if (OCTET_STRING_fromBuf(
          &sib->assistanceDataElement_r15,
          reinterpret_cast<const char*>(bytes.data()), bytes.size()))
    throw std::bad_alloc();
  auto wrapped = encode(asn_DEF_AssistanceDataSIBelement_r15, sib.get());
  if (wrapped.size() > 2048)
    throw std::invalid_argument(
        "posSIB exceeds 2048 bytes; segmentation required");
  return {type, std::move(bytes), std::move(wrapped)};
}
}  // namespace

std::vector<EncodedPosSib> encode_positioning_assistance(
    const PositioningAssistance& input) {
  range(input.value_tag, 0, 63, "value tag");
  if (input.trps.empty() || input.trps.size() > 256)
    throw std::invalid_argument("assistance requires 1..256 TRPs");
  using Frequency = std::array<long, 6>;
  using Sets      = std::vector<const TrpPrsResourceSet*>;
  std::map<Frequency, std::map<long, Sets>> layers;
  std::map<long, const AssistanceTrp*> trps;
  std::set<std::pair<uint64_t, long>> identities;
  for (const auto& t : input.trps) {
    range(t.dl_prs_id, 0, 255, "DL-PRS ID");
    if (!trps.emplace(t.dl_prs_id, &t).second ||
        !identities.emplace(t.gnb_id, t.trp.id).second)
      throw std::invalid_argument("duplicate DL-PRS or source TRP identity");
    if (t.trp.has_unmapped_extensions ||
        !t.trp.unhandled_information_types.empty())
      throw std::invalid_argument("TRP has unmapped assistance information");
    if (!t.trp.prs || t.trp.prs->empty())
      throw std::invalid_argument("TRP PRS configuration missing");
    range(t.timing.sfn_offset, 0, 1023, "SFN offset");
    range(t.timing.subframe_offset, 0, 9, "subframe offset");
    range(t.timing.expected_rstd, -3841, 3841, "expected RSTD");
    range(t.timing.uncertainty, 0, 246, "RSTD uncertainty");
    if (t.dl_prs_id == input.reference_dl_prs_id &&
        (t.timing.sfn_offset || t.timing.subframe_offset ||
         t.timing.expected_rstd || t.timing.uncertainty))
      throw std::invalid_argument("reference TRP timing must be zero");
    std::set<long> ids;
    for (const auto& s : *t.trp.prs) {
      if (!ids.insert(s.id).second)
        throw std::invalid_argument("duplicate PRS set ID");
      Frequency key{s.subcarrier_spacing, s.bandwidth,
                    s.start_prb,          s.point_a,
                    s.comb_size,          s.cyclic_prefix};
      layers[key][t.dl_prs_id].push_back(&s);
    }
  }
  if (!trps.count(input.reference_dl_prs_id))
    throw std::invalid_argument("reference TRP missing");
  if (layers.size() > 4)
    throw std::invalid_argument("more than four positioning frequency layers");
  auto prs = root<NR_DL_PRS_AssistanceData_r16_t>(
      asn_DEF_NR_DL_PRS_AssistanceData_r16);
  auto loc =
      root<NR_UEB_TRP_LocationData_r16_t>(asn_DEF_NR_UEB_TRP_LocationData_r16);
  prs->nr_DL_PRS_ReferenceInfo_r16.dl_PRS_ID_r16 = input.reference_dl_prs_id;
  for (const auto& [key, entries] : layers) {
    if (entries.size() > 64)
      throw std::invalid_argument("more than 64 TRPs per frequency layer");
    auto* frequency = allocate<NR_DL_PRS_AssistanceDataPerFreq_r16_t>();
    append(prs->nr_DL_PRS_AssistanceDataList_r16.list, frequency);
    auto& f = frequency->nr_DL_PRS_PositioningFrequencyLayer_r16;
    f.dl_PRS_SubcarrierSpacing_r16 = key[0];
    f.dl_PRS_ResourceBandwidth_r16 = key[1];
    f.dl_PRS_StartPRB_r16          = key[2];
    f.dl_PRS_PointA_r16            = key[3];
    f.dl_PRS_CombSizeN_r16         = key[4];
    f.dl_PRS_CyclicPrefix_r16      = key[5];
    range(key[0], 0, 3, "SCS");
    range(key[4], 0, 3, "comb");
    range(key[5], 0, 1, "CP");
    auto* locations = allocate<NR_TRP_LocationInfoPerFreqLayer_r16_t>();
    append(loc->nr_trp_LocationInfo_r16.list, locations);
    locations->referencePoint_r16 = allocate<ReferencePoint_r16_t>();
    reference_point(*locations->referencePoint_r16, input.reference);
    for (const auto& [id, sets] : entries) {
      if (sets.size() > 2)
        throw std::invalid_argument("more than two PRS sets per TRP per layer");
      const auto& t = *trps.at(id);
      auto* p       = allocate<NR_DL_PRS_AssistanceDataPerTRP_r16_t>();
      append(frequency->nr_DL_PRS_AssistanceDataPerFreq_r16.list, p);
      p->dl_PRS_ID_r16 = id;
      identity(t.trp, p->nr_PhysCellID_r16, p->nr_CellGlobalID_r16);
      p->nr_DL_PRS_SFN0_Offset_r16.sfn_Offset_r16 = t.timing.sfn_offset;
      p->nr_DL_PRS_SFN0_Offset_r16.integerSubframeOffset_r16 =
          t.timing.subframe_offset;
      p->nr_DL_PRS_ExpectedRSTD_r16             = t.timing.expected_rstd;
      p->nr_DL_PRS_ExpectedRSTD_Uncertainty_r16 = t.timing.uncertainty;
      for (const auto* s : sets) {
        auto* set = allocate<NR_DL_PRS_ResourceSet_r16_t>();
        append(p->nr_DL_PRS_Info_r16.nr_DL_PRS_ResourceSetList_r16.list, set);
        resource_set(*set, *s, t);
      }
      auto* l = allocate<TRP_LocationInfoElement_r16_t>();
      append(locations->trp_LocationInfoList_r16.list, l);
      l->dl_PRS_ID_r16 = id;
      identity(t.trp, l->nr_PhysCellID_r16, l->nr_CellGlobalID_r16);
      l->trp_Location_r16 = allocate<RelativeLocation_r16_t>();
      auto& r             = *l->trp_Location_r16;
      range(t.location.angular_units, 0, 3, "geodetic angular units");
      range(t.location.height_units, 0, 2, "geodetic height units");
      r.milli_arc_second_units_r16              = t.location.angular_units;
      r.height_units_r16                        = t.location.height_units;
      r.delta_latitude_r16.delta_Latitude_r16   = t.location.delta_latitude;
      r.delta_longitude_r16.delta_Longitude_r16 = t.location.delta_longitude;
      r.delta_height_r16.delta_Height_r16       = t.location.delta_height;
      // Source uncertainty is not copied: the inspected RAN reports
      // placeholders. Resource-specific ARPs are omitted only under the
      // caller's co-location declaration.
    }
  }
  std::vector<EncodedPosSib> result;
  result.push_back(wrap(
      1, encode(asn_DEF_NR_DL_PRS_AssistanceData_r16, prs.get()),
      input.value_tag));
  result.push_back(wrap(
      2, encode(asn_DEF_NR_UEB_TRP_LocationData_r16, loc.get()),
      input.value_tag));
  return result;
}
}  // namespace oai::lmf::app
