/* SPDX-License-Identifier: LicenseRef-CSSL-1.0 */
#include <cstdlib>
#include <set>
#include <stdexcept>
#include <string>

#include "../nrppa/InitiatingMessage.h"
#include "../nrppa/NRPPA-PDU.h"
#include "../nrppa/PosSIB-Segments.h"
#include "../nrppa/PosSIBs.h"
#include "../nrppa/ProcedureCode.h"
#include "../nrppa/ProtocolIE-Field.h"
#include "../nrppa/ProtocolIE-ID.h"
#include "../nrppa/SystemInformation.h"
#include "../nrppa/per_encoder.h"
#include "positioning_assistance.hpp"

namespace oai::lmf::app {
namespace {
template<typename T>
T* allocate() {
  auto* p = static_cast<T*>(std::calloc(1, sizeof(T)));
  if (!p) throw std::bad_alloc();
  return p;
}
template<typename List, typename T>
void append(List& list, T* p) {
  if (ASN_SEQUENCE_ADD(&list, p)) {
    std::free(p);
    throw std::bad_alloc();
  }
}
}  // namespace
void FreeAssistanceControl::operator()(NRPPA_PDU* p) const {
  ASN_STRUCT_FREE(asn_DEF_NRPPA_PDU, p);
}
AssistanceControl make_assistance_control(
    long id, bool start, int period, const std::vector<EncodedPosSib>& sibs) {
  if (id < 0 || id > 32767)
    throw std::invalid_argument("invalid NRPPa transaction ID");
  const int periods[] = {80, 160, 320, 640, 1280, 2560, 5120};
  long index          = -1;
  for (int i = 0; i < 7; ++i)
    if (periods[i] == period) index = i;
  if (start && (index < 0 || sibs.size() != 2))
    throw std::invalid_argument(
        "start requires both posSIBs and a valid periodicity");
  if (!start && !sibs.empty())
    throw std::invalid_argument("stop must not replace assistance data");
  AssistanceControl pdu(allocate<NRPPA_PDU_t>());
  pdu->present = NRPPA_PDU_PR_initiatingMessage;
  auto* msg = pdu->choice.initiatingMessage = allocate<InitiatingMessage_t>();
  msg->procedureCode      = ProcedureCode_id_assistanceInformationControl;
  msg->criticality        = Criticality_reject;
  msg->nrppatransactionID = id;
  msg->value.present = InitiatingMessage__value_PR_AssistanceInformationControl;
  auto& ies = msg->value.choice.AssistanceInformationControl.protocolIEs.list;
  auto* broadcast = allocate<AssistanceInformationControl_IEs_t>();
  append(ies, broadcast);
  broadcast->id          = ProtocolIE_ID_id_Broadcast;
  broadcast->criticality = Criticality_reject;
  broadcast->value.present =
      AssistanceInformationControl_IEs__value_PR_Broadcast;
  broadcast->value.choice.Broadcast = start ? Broadcast_start : Broadcast_stop;
  if (start) {
    auto* info = allocate<AssistanceInformationControl_IEs_t>();
    append(ies, info);
    info->id          = ProtocolIE_ID_id_Assistance_Information;
    info->criticality = Criticality_reject;
    info->value.present =
        AssistanceInformationControl_IEs__value_PR_Assistance_Information;
    auto& si_list =
        info->value.choice.Assistance_Information.systemInformation.list;
    std::set<int> types;
    for (const auto& encoded : sibs) {
      if ((encoded.subtype != 1 && encoded.subtype != 2) ||
          !types.insert(encoded.subtype).second || encoded.wrapped.empty() ||
          encoded.wrapped.size() > 2048)
        throw std::invalid_argument(
            "invalid or oversized posSIB; segmentation required");
      auto* si = allocate<SystemInformation__Member>();
      append(si_list, si);
      si->broadcastPeriodicity = index;
      auto* sib                = allocate<PosSIBs__Member>();
      append(si->posSIBs.list, sib);
      sib->posSIB_Type = encoded.subtype == 1 ? PosSIB_Type_posSibType6_1 :
                                                PosSIB_Type_posSibType6_2;
      auto* segment    = allocate<PosSIB_Segments__Member>();
      append(sib->posSIB_Segments.list, segment);
      if (OCTET_STRING_fromBuf(
              &segment->assistanceDataSIBelement,
              reinterpret_cast<const char*>(encoded.wrapped.data()),
              encoded.wrapped.size()))
        throw std::bad_alloc();
    }
  }
  return pdu;
}
std::vector<uint8_t> encode_assistance_control(const NRPPA_PDU& pdu) {
  char error[512]{};
  size_t size = sizeof(error);
  if (asn_check_constraints(&asn_DEF_NRPPA_PDU, &pdu, error, &size))
    throw std::invalid_argument(error);
  void* buffer = nullptr;
  const auto length =
      aper_encode_to_new_buffer(&asn_DEF_NRPPA_PDU, nullptr, &pdu, &buffer);
  std::unique_ptr<void, decltype(&std::free)> owner(buffer, &std::free);
  if (length <= 0) throw std::runtime_error("NRPPa assistance encoding failed");
  const auto* first = static_cast<uint8_t*>(buffer);
  return {first, first + length};
}
}  // namespace oai::lmf::app
