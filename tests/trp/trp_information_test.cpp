/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>

#include "CGI-NR.h"
#include "GeographicalCoordinates.h"
#include "NG-RANAccessPointPosition.h"
#include "PRSConfiguration.h"
#include "PRSMuting.h"
#include "PRSMutingOption1.h"
#include "PRSResource-Item.h"
#include "PRSResource-QCLInfo.h"
#include "PRSResource-QCLSourceSSB.h"
#include "PRSResourceSet-Item.h"
#include "RelativeCartesianLocation.h"
#include "TRPInformation.h"
#include "TRPInformationTypeItem.h"
#include "TRPInformationTypeResponseItem.h"
#include "TRPPositionDirect.h"
#include "TRPPositionReferenced.h"
#include "lmf_trp.hpp"
#include "per_decoder.h"
#include "per_encoder.h"

using namespace oai::lmf::app;

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

template <typename T>
T* allocate() {
  auto* p = static_cast<T*>(std::calloc(1, sizeof(T)));
  if (!p) throw std::bad_alloc();
  return p;
}

struct FreeInformation {
  void operator()(TRPInformation_t* p) const {
    ASN_STRUCT_FREE(asn_DEF_TRPInformation, p);
  }
};
using Information = std::unique_ptr<TRPInformation_t, FreeInformation>;

TRPInformationTypeResponseItem_t* add(TRPInformation_t& info,
                                      TRPInformationTypeResponseItem_PR type) {
  auto* item = allocate<TRPInformationTypeResponseItem_t>();
  item->present = type;
  require(
      ASN_SEQUENCE_ADD(&info.tRPInformationTypeResponseList.list, item) == 0,
      "sequence allocation failed");
  return item;
}

Information fixture() {
  Information info(allocate<TRPInformation_t>());
  info->tRP_ID = 17;
  auto* cgi_item = add(*info, TRPInformationTypeResponseItem_PR_cGI_NR);
  auto* cgi = cgi_item->choice.cGI_NR = allocate<CGI_NR_t>();
  const char plmn[] = {0x02, static_cast<char>(0xf8), 0x59};
  OCTET_STRING_fromBuf(&cgi->pLMN_Identity, plmn, sizeof(plmn));
  const char nci[] = {0x12, 0x34, 0x56, 0x78, static_cast<char>(0x90)};
  cgi->nRcellIdentifier.buf = static_cast<uint8_t*>(std::malloc(sizeof(nci)));
  std::copy_n(reinterpret_cast<const uint8_t*>(nci), sizeof(nci),
              cgi->nRcellIdentifier.buf);
  cgi->nRcellIdentifier.size = sizeof(nci);
  cgi->nRcellIdentifier.bits_unused = 4;
  add(*info, TRPInformationTypeResponseItem_PR_pCI_NR)->choice.pCI_NR = 1007;
  add(*info, TRPInformationTypeResponseItem_PR_aRFCN)->choice.aRFCN = 640008;

  auto* prs = add(*info, TRPInformationTypeResponseItem_PR_pRSConfiguration);
  prs->choice.pRSConfiguration = allocate<PRSConfiguration_t>();
  auto* set = allocate<PRSResourceSet_Item_t>();
  ASN_SEQUENCE_ADD(&prs->choice.pRSConfiguration->pRSResourceSet_List.list,
                   set);
  set->pRSResourceSetID = 0;
  set->subcarrierSpacing = 1;
  set->pRSbandwidth = 21;  // 104 RBs, encoded in four-RB steps from 24 RBs.
  set->pointA = 640008;
  set->combSize = 1;
  set->resourceSetPeriodicity = 5;  // n20
  set->resourceSetSlotOffset = 1;
  set->resourceRepetitionFactor = 0;  // rf1
  set->resourceNumberofSymbols = 3;
  set->pRSResourceTransmitPower = -10;
  auto* resource = allocate<PRSResource_Item_t>();
  ASN_SEQUENCE_ADD(&set->pRSResource_List.list, resource);
  resource->pRSResourceID = 7;
  resource->sequenceID = 4095;
  resource->rEOffset = 3;
  resource->resourceSlotOffset = 2;
  resource->resourceSymbolOffset = 1;
  resource->qCLInfo = allocate<PRSResource_QCLInfo_t>();
  resource->qCLInfo->present = PRSResource_QCLInfo_PR_qCLSourceSSB;
  auto* ssb = resource->qCLInfo->choice.qCLSourceSSB =
      allocate<PRSResource_QCLSourceSSB_t>();
  ssb->pCI_NR = 1007;
  ssb->sSB_Index = allocate<SSB_Index_t>();
  *ssb->sSB_Index = 63;
  set->pRSMuting = allocate<PRSMuting_t>();
  auto* muting = set->pRSMuting->pRSMutingOption1 =
      allocate<PRSMutingOption1_t>();
  muting->mutingPattern.present = DL_PRSMutingPattern_PR_six;
  auto& bits = muting->mutingPattern.choice.six;
  bits.buf = static_cast<uint8_t*>(std::malloc(1));
  bits.buf[0] = 0xa8;  // 101010, with two padding bits.
  bits.size = 1;
  bits.bits_unused = 2;
  muting->mutingBitRepetitionFactor = 2;

  auto* geo_item =
      add(*info, TRPInformationTypeResponseItem_PR_geographicalCoordinates);
  auto* geo = geo_item->choice.geographicalCoordinates =
      allocate<GeographicalCoordinates_t>();
  geo->tRPPositionDefinitionType.present =
      TRPPositionDefinitionType_PR_referenced;
  auto* ref = geo->tRPPositionDefinitionType.choice.referenced =
      allocate<TRPPositionReferenced_t>();
  ref->referencePoint.present = ReferencePoint_PR_relativeCoordinateID;
  ref->referencePoint.choice.relativeCoordinateID = 2;
  ref->referencePointType.present =
      TRPReferencePointType_PR_tRPPositionRelativeCartesian;
  auto* loc = ref->referencePointType.choice.tRPPositionRelativeCartesian =
      allocate<RelativeCartesianLocation_t>();
  loc->xYZunit = 2;
  loc->xvalue = 7100;
  loc->yvalue = 1100;
  loc->zvalue = -4100;
  loc->locationUncertainty.horizontalUncertainty = 1;
  loc->locationUncertainty.horizontalConfidence = 2;
  loc->locationUncertainty.verticalUncertainty = 3;
  loc->locationUncertainty.verticalConfidence = 4;
  return info;
}

void ownership_and_wire_decode() {
  auto source = fixture();
  void* encoded = nullptr;
  const auto size = aper_encode_to_new_buffer(&asn_DEF_TRPInformation, nullptr,
                                              source.get(), &encoded);
  require(size > 0, "fixture APER encoding failed");
  TRPInformation_t* raw = nullptr;
  // ASan's fake stack invalidates asn1c's stack-address-distance heuristic.
  // This bounded fixture uses an explicit context; production limits are
  // unchanged.
  asn_codec_ctx_t context{};
  auto decoded =
      aper_decode_complete(&context, &asn_DEF_TRPInformation,
                           reinterpret_cast<void**>(&raw), encoded, size);
  std::free(encoded);
  Information wire(raw);
  require(decoded.code == RC_OK, "fixture APER decoding failed");
  auto trp = parse_trp_information(*wire);
  wire.reset();
  source.reset();
  require(trp.id == 17 && trp.nr_cell_identity == 0x123456789ULL,
          "identity lost");
  require(trp.plmn_identity && (*trp.plmn_identity)[1] == 0xf8, "PLMN lost");
  require(trp.pci == 1007 && trp.reported_arfcn == 640008,
          "carrier identity lost");
  require(trp.relativeCoordinateID == 2 && trp.relativeCartesianLocation,
          "coordinates lost");
  require(trp.relativeCartesianLocation->zvalue == -4100 &&
              trp.relativeCartesianLocation->xYZunit == 2,
          "coordinate value/unit lost");
  require(trp.relativeCartesianLocation->uncertainty.vertical_confidence == 4,
          "uncertainty lost");
  require(trp.prs && trp.prs->size() == 1, "PRS configuration lost");
  const auto& set = trp.prs->at(0);
  require(set.bandwidth == 21 && set.point_a == 640008 &&
              set.periodicity == 5 && set.repetition_factor == 0 &&
              set.transmit_power == -10,
          "PRS set changed");
  const auto& r = set.resources.at(0);
  require(r.id == 7 && r.sequence_id == 4095 && r.re_offset == 3 &&
              r.slot_offset == 2 && r.symbol_offset == 1,
          "PRS resource changed");
  const auto& ssb = std::get<TrpQclSsb>(r.qcl);
  require(ssb.pci == 1007 && ssb.ssb_index == 63, "QCL lost after PDU free");
  require(set.muting &&
              set.muting->option1 == std::vector<bool>({1, 0, 1, 0, 1, 0}) &&
              set.muting->bit_repetition_factor == 2,
          "muting bits/padding changed");
  require(!trp.sfn_initialization_time && !trp.reference_position &&
              !trp.direct_position,
          "missing timing/geographic origin was fabricated");
  require(trp.received_at.time_since_epoch().count() > 0, "timestamp missing");
}

void missing_and_invalid_fields() {
  Information minimal(allocate<TRPInformation_t>());
  minimal->tRP_ID = 1;
  add(*minimal, TRPInformationTypeResponseItem_PR_pCI_NR)->choice.pCI_NR = 0;
  auto trp = parse_trp_information(*minimal);
  require(trp.pci == 0 && !trp.prs && !trp.relativeCartesianLocation &&
              !trp.plmn_identity && !trp.nr_cell_identity,
          "absence confused with zero");
  add(*minimal, TRPInformationTypeResponseItem_PR_pCI_NR)->choice.pCI_NR = 1;
  bool rejected = false;
  try {
    parse_trp_information(*minimal);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  require(rejected, "duplicate information type accepted");

  auto bad = fixture();
  bad->tRPInformationTypeResponseList.list.array[1]->choice.pCI_NR = 1008;
  rejected = false;
  try {
    parse_trp_information(*bad);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  require(rejected, "out-of-range PCI accepted");

  bad = fixture();
  auto* set = bad->tRPInformationTypeResponseList.list.array[3]
                  ->choice.pRSConfiguration->pRSResourceSet_List.list.array[0];
  set->pRSResourceTransmitPower = 51;
  rejected = false;
  try {
    parse_trp_information(*bad);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  require(rejected, "invalid later SEQUENCE member accepted");
}

void timing_and_geographic_position() {
  Information info(allocate<TRPInformation_t>());
  info->tRP_ID = 2;
  auto* time =
      add(*info, TRPInformationTypeResponseItem_PR_sFNInitialisationTime);
  time->choice.sFNInitialisationTime.buf =
      static_cast<uint8_t*>(std::calloc(8, 1));
  time->choice.sFNInitialisationTime.size = 8;
  time->choice.sFNInitialisationTime.buf[7] = 123;
  auto* item =
      add(*info, TRPInformationTypeResponseItem_PR_geographicalCoordinates);
  auto* geo = item->choice.geographicalCoordinates =
      allocate<GeographicalCoordinates_t>();
  geo->tRPPositionDefinitionType.present = TRPPositionDefinitionType_PR_direct;
  auto* direct = geo->tRPPositionDefinitionType.choice.direct =
      allocate<TRPPositionDirect_t>();
  direct->accuracy.present = TRPPositionDirectAccuracy_PR_tRPPosition;
  auto* p = direct->accuracy.choice.tRPPosition =
      allocate<NG_RANAccessPointPosition_t>();
  p->latitudeSign = 1;
  p->latitude = 123;
  p->longitude = -456;
  p->directionOfAltitude = 1;
  p->altitude = 50;
  p->confidence = 95;
  const auto trp = parse_trp_information(*info);
  info.reset();
  require(
      trp.sfn_initialization_time && trp.sfn_initialization_time->at(7) == 123,
      "timing not owned");
  require(trp.direct_position && trp.direct_position->latitude_sign == 1 &&
              trp.direct_position->longitude == -456 &&
              trp.direct_position->altitude_direction == 1 &&
              trp.direct_position->horizontal_confidence == 95,
          "absolute geographic position lost");
  require(!trp.relativeCartesianLocation, "fabricated Cartesian origin");
}

void request_selection() {
  const auto base = trp_information_request_types(false);
  require(base == std::vector<long>({TRPInformationTypeItem_nG_RAN_CGI,
                                     TRPInformationTypeItem_geoCoord}),
          "legacy request changed");
  const auto prs = trp_information_request_types(true);
  require(prs.size() == 5 &&
              std::find(prs.begin(), prs.end(),
                        TRPInformationTypeItem_pRSConfig) != prs.end(),
          "PRS request missing");
  for (auto unsupported :
       {TRPInformationTypeItem_sFNInitTime, TRPInformationTypeItem_sSBInfo,
        TRPInformationTypeItem_spatialDirectInfo})
    require(std::find(prs.begin(), prs.end(), unsupported) == prs.end(),
            "unsupported information requested");
}

int main() {
  try {
    ownership_and_wire_decode();
    missing_and_invalid_fields();
    timing_and_geographic_position();
    request_selection();
    std::cout << "TRP collection tests passed\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
