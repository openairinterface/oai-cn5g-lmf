/* SPDX-License-Identifier: LicenseRef-CSSL-1.0 */
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include "../../src/lpp/AssistanceDataSIBelement-r15.h"
#include "../../src/lpp/NR-DL-PRS-AssistanceData-r16.h"
#include "../../src/lpp/NR-DL-PRS-AssistanceDataPerFreq-r16.h"
#include "../../src/lpp/NR-DL-PRS-AssistanceDataPerTRP-r16.h"
#include "../../src/lpp/NR-DL-PRS-ResourceSet-r16.h"
#include "../../src/lpp/NR-TRP-LocationInfoPerFreqLayer-r16.h"
#include "../../src/lpp/NR-UEB-TRP-LocationData-r16.h"
#include "../../src/lpp/RelativeLocation-r16.h"
#include "../../src/lpp/TRP-LocationInfoElement-r16.h"
#include "../../src/nrppa/InitiatingMessage.h"
#include "../../src/nrppa/NRPPA-PDU.h"
#include "../../src/nrppa/ProcedureCode.h"
#include "../../src/nrppa/ProtocolIE-Field.h"
#include "../../src/nrppa/ResponseTime.h"
#include "../../src/nrppa/per_decoder.h"
#include "positioning_assistance.hpp"
using namespace oai::lmf::app;
extern "C" asn_TYPE_descriptor_t asn_DEF_LPP_ResponseTime;
void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}
template <typename T>
struct Free {
  const asn_TYPE_descriptor_t* td;
  void operator()(T* p) const {
    td->op->free_struct(td, p, ASFM_FREE_EVERYTHING);
  }
};
template <typename T>
auto decode(const asn_TYPE_descriptor_t& td, const std::vector<uint8_t>& bytes,
            bool aligned = false) {
  T* p = nullptr;
  asn_codec_ctx_t context{};
  const auto rc =
      aligned
          ? aper_decode_complete(&context, &td, reinterpret_cast<void**>(&p),
                                 bytes.data(), bytes.size())
          : uper_decode_complete(&context, &td, reinterpret_cast<void**>(&p),
                                 bytes.data(), bytes.size());
  std::unique_ptr<T, Free<T>> owner(p, Free<T>{&td});
  check(rc.code == RC_OK, "decoding failed");
  return owner;
}
PositioningAssistance fixture() {
  PositioningAssistance input{};
  input.value_tag = 3;
  input.reference_dl_prs_id = 12;
  input.periodicity_ms = 160;
  input.reference = {false, 0, 123, 456, 0, 50, 5, 4, 0, 4, 90, 90};
  Trp trp;
  trp.id = 1;
  trp.plmn_identity = std::array<uint8_t, 3>{0x02, 0xf8, 0x59};
  trp.nr_cell_identity = 0x123456789ULL;
  trp.pci = 42;
  TrpPrsResourceSet set{};
  set.id = 0;
  set.subcarrier_spacing = 1;
  set.bandwidth = 21;
  set.point_a = 640008;
  set.comb_size = 1;
  set.periodicity = 5;
  set.slot_offset = 1;
  set.number_of_symbols = 3;
  set.transmit_power = -10;
  set.resources.push_back({7, 4095, 3, 2, 1, {}});
  trp.prs = std::vector<TrpPrsResourceSet>{set};
  input.trps.push_back(
      {17, trp, 12, {0, 0, 0, 0}, {2, 2, 0, 0, 0, {}}, -10, std::nullopt});
  trp.id = 2;
  trp.nr_cell_identity = 0x12345678aULL;
  input.trps.push_back({18,
                        trp,
                        13,
                        {1, 2, -30, 4},
                        {2, 2, -100, 200, 3, {}},
                        -9,
                        std::nullopt});
  return input;
}
void round_trip() {
  const auto input = fixture();
  const auto sibs = encode_positioning_assistance(input);
  check(sibs.size() == 2, "missing posSIB");
  for (const auto& sib : sibs) {
    const auto wrapper = decode<AssistanceDataSIBelement_r15_t>(
        asn_DEF_AssistanceDataSIBelement_r15, sib.wrapped);
    check(wrapper->valueTag_r15 && *wrapper->valueTag_r15 == 3,
          "wrong value tag");
    const auto& octets = wrapper->assistanceDataElement_r15;
    check(std::vector<uint8_t>(octets.buf, octets.buf + octets.size) ==
              sib.payload,
          "wrapper payload differs");
  }
  const auto prs = decode<NR_DL_PRS_AssistanceData_r16_t>(
      asn_DEF_NR_DL_PRS_AssistanceData_r16, sibs[0].payload);
  check(prs->nr_DL_PRS_ReferenceInfo_r16.dl_PRS_ID_r16 == 12,
        "wrong reference");
  const auto* freq = prs->nr_DL_PRS_AssistanceDataList_r16.list.array[0];
  check(freq->nr_DL_PRS_AssistanceDataPerFreq_r16.list.count == 2,
        "wrong TRP count");
  const auto* trp = freq->nr_DL_PRS_AssistanceDataPerFreq_r16.list.array[1];
  check(trp->dl_PRS_ID_r16 == 13 && trp->nr_DL_PRS_ExpectedRSTD_r16 == -30,
        "timing lost");
  check(trp->nr_DL_PRS_SFN0_Offset_r16.sfn_Offset_r16 == 1, "SFN offset lost");
  const auto* set =
      trp->nr_DL_PRS_Info_r16.nr_DL_PRS_ResourceSetList_r16.list.array[0];
  check(!set->dl_PRS_ResourceRepetitionFactor_r16 &&
            !set->dl_PRS_ResourceTimeGap_r16,
        "rf1 mapping incorrect");
  const auto& periodic = set->dl_PRS_Periodicity_and_ResourceSetSlotOffset_r16;
  check(
      periodic.present ==
              NR_DL_PRS_Periodicity_and_ResourceSetSlotOffset_r16_PR_scs30_r16 &&
          periodic.choice.scs30_r16->present ==
              NR_DL_PRS_Periodicity_and_ResourceSetSlotOffset_r16__scs30_r16_PR_n20_r16 &&
          periodic.choice.scs30_r16->choice.n20_r16 == 1,
      "periodicity mapping incorrect");
  const auto loc = decode<NR_UEB_TRP_LocationData_r16_t>(
      asn_DEF_NR_UEB_TRP_LocationData_r16, sibs[1].payload);
  const auto* locations = loc->nr_trp_LocationInfo_r16.list.array[0];
  check(locations->referencePoint_r16 != nullptr,
        "missing geographic reference");
  const auto* second = locations->trp_LocationInfoList_r16.list.array[1];
  check(second->dl_PRS_ID_r16 == 13 &&
            second->trp_Location_r16->delta_latitude_r16.delta_Latitude_r16 ==
                -100,
        "location mapping incorrect");
  auto pdu = make_assistance_control(127, true, 160, sibs);
  const auto wire = encode_assistance_control(*pdu);
  const auto decoded = decode<NRPPA_PDU_t>(asn_DEF_NRPPA_PDU, wire, true);
  const auto* message = decoded->choice.initiatingMessage;
  check(message->criticality == Criticality_reject &&
            message->procedureCode ==
                ProcedureCode_id_assistanceInformationControl &&
            message->nrppatransactionID == 127,
        "wrong NRPPa envelope");
  const auto& ies =
      message->value.choice.AssistanceInformationControl.protocolIEs.list;
  check(
      ies.count == 2 && ies.array[0]->value.choice.Broadcast == Broadcast_start,
      "missing broadcast start");
  const auto& si =
      ies.array[1]->value.choice.Assistance_Information.systemInformation.list;
  check(si.count == 2, "wrong SI count");
  for (int i = 0; i < 2; ++i) {
    const auto& bytes = si.array[i]
                            ->posSIBs.list.array[0]
                            ->posSIB_Segments.list.array[0]
                            ->assistanceDataSIBelement;
    check(std::vector<uint8_t>(bytes.buf, bytes.buf + bytes.size) ==
              sibs[i].wrapped,
          "NRPPa payload changed");
  }
  auto stop = make_assistance_control(128, false, 80, {});
  const auto stopped = decode<NRPPA_PDU_t>(
      asn_DEF_NRPPA_PDU, encode_assistance_control(*stop), true);
  check(stopped->choice.initiatingMessage->value.choice
                .AssistanceInformationControl.protocolIEs.list.count == 1,
        "stop contains assistance");
  check(&asn_DEF_LPP_ResponseTime != &asn_DEF_ResponseTime,
        "protocol descriptor collision");
}
void frequency_and_optional_fields() {
  auto input = fixture();
  for (int scs = 0; scs < 4; ++scs) {
    auto variant = input;
    const int indices[] = {0, 2, 4, 6};
    for (auto& t : variant.trps) {
      auto& set = t.trp.prs->at(0);
      set.subcarrier_spacing = scs;
      set.periodicity = indices[scs];
      set.repetition_factor = 1;
      set.time_gap = 2;
      set.muting =
          TrpPrsMuting{std::vector<bool>{1, 0, 1, 0, 1, 0}, 2, std::nullopt};
      set.resources[0].qcl = TrpQclPrs{0, 7};
    }
    const auto sibs = encode_positioning_assistance(variant);
    const auto decoded = decode<NR_DL_PRS_AssistanceData_r16_t>(
        asn_DEF_NR_DL_PRS_AssistanceData_r16, sibs[0].payload);
    const auto* set =
        decoded->nr_DL_PRS_AssistanceDataList_r16.list.array[0]
            ->nr_DL_PRS_AssistanceDataPerFreq_r16.list.array[0]
            ->nr_DL_PRS_Info_r16.nr_DL_PRS_ResourceSetList_r16.list.array[0];
    check(set->dl_PRS_ResourceRepetitionFactor_r16 &&
              *set->dl_PRS_ResourceRepetitionFactor_r16 == 0 &&
              *set->dl_PRS_ResourceTimeGap_r16 == 2,
          "rf2/time-gap mapping incorrect");
    check(set->dl_PRS_Periodicity_and_ResourceSetSlotOffset_r16.present ==
              scs + 1,
          "SCS-specific periodicity choice incorrect");
    check(set->dl_PRS_MutingOption1_r16 != nullptr, "muting lost");
  }
  // Distinct frequency layers must retain matching order in both posSIBs.
  auto second = input.trps[0].trp.prs->at(0);
  second.id = 1;
  second.point_a += 100;
  input.trps[0].trp.prs->push_back(second);
  const auto sibs = encode_positioning_assistance(input);
  const auto prs = decode<NR_DL_PRS_AssistanceData_r16_t>(
      asn_DEF_NR_DL_PRS_AssistanceData_r16, sibs[0].payload);
  const auto loc = decode<NR_UEB_TRP_LocationData_r16_t>(
      asn_DEF_NR_UEB_TRP_LocationData_r16, sibs[1].payload);
  check(prs->nr_DL_PRS_AssistanceDataList_r16.list.count == 2 &&
            loc->nr_trp_LocationInfo_r16.list.count == 2,
        "frequency layer count mismatch");
  check(loc->nr_trp_LocationInfo_r16.list.array[1]
                ->trp_LocationInfoList_r16.list.count == 1,
        "TRP membership changed across frequency layers");
}
void reject_invalid() {
  auto bad = fixture();
  bad.trps[1].timing.uncertainty = 247;
  bool rejected = false;
  try {
    encode_positioning_assistance(bad);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  check(rejected, "invalid uncertainty accepted");
  bad = fixture();
  bad.trps[1].dl_prs_id = 12;
  rejected = false;
  try {
    encode_positioning_assistance(bad);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  check(rejected, "duplicate identity accepted");
  bad = fixture();
  bad.trps[0].trp.prs->at(0).periodicity = 0;
  rejected = false;
  try {
    encode_positioning_assistance(bad);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  check(rejected, "invalid SCS/periodicity accepted");
  bad = fixture();
  bad.trps[1].location.delta_latitude = -1025;
  rejected = false;
  try {
    encode_positioning_assistance(bad);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  check(rejected, "invalid location accepted");
}
int main(int argc, char** argv) {
  try {
    if (argc == 2) {
      const auto sibs = encode_positioning_assistance(fixture());
      for (const auto& sib : sibs) {
        const auto prefix =
            std::string(argv[1]) + "-6-" + std::to_string(sib.subtype);
        std::ofstream(prefix + ".bin", std::ios::binary)
            .write(reinterpret_cast<const char*>(sib.payload.data()),
                   sib.payload.size());
        std::ofstream(prefix + "-wrapped.bin", std::ios::binary)
            .write(reinterpret_cast<const char*>(sib.wrapped.data()),
                   sib.wrapped.size());
      }
      const auto pdu = make_assistance_control(127, true, 160, sibs);
      const auto bytes = encode_assistance_control(*pdu);
      std::ofstream(std::string(argv[1]) + "-control.bin", std::ios::binary)
          .write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
    round_trip();
    frequency_and_optional_fields();
    reject_invalid();
    std::cout << "posSIB and NRPPa assistance tests passed\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
