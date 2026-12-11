/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include "lmf_trp.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>
#include <string>

#include "../nrppa/CGI-NR.h"
#include "../nrppa/GeographicalCoordinates.h"
#include "../nrppa/NG-RANAccessPointPosition.h"
#include "../nrppa/NGRANHighAccuracyAccessPointPosition.h"
#include "../nrppa/PRSConfiguration.h"
#include "../nrppa/PRSMuting.h"
#include "../nrppa/PRSMutingOption1.h"
#include "../nrppa/PRSMutingOption2.h"
#include "../nrppa/PRSResource-Item.h"
#include "../nrppa/PRSResource-QCLInfo.h"
#include "../nrppa/PRSResource-QCLSourcePRS.h"
#include "../nrppa/PRSResource-QCLSourceSSB.h"
#include "../nrppa/PRSResourceSet-Item.h"
#include "../nrppa/RelativeCartesianLocation.h"
#include "../nrppa/RelativeGeodeticLocation.h"
#include "../nrppa/TRPInformation.h"
#include "../nrppa/TRPInformationTypeItem.h"
#include "../nrppa/TRPInformationTypeResponseItem.h"
#include "../nrppa/TRPPositionDirect.h"
#include "../nrppa/TRPPositionReferenced.h"

namespace oai::lmf::app {
namespace {

template<typename List>
void check_list(const List& list, int maximum, const char* name) {
  if (list.count < 1 || list.count > maximum || !list.array)
    throw std::invalid_argument(std::string("invalid ") + name + " list size");
  for (int i = 0; i < list.count; ++i)
    if (!list.array[i])
      throw std::invalid_argument(std::string("null item in ") + name);
}

TrpLocationUncertainty uncertainty(const LocationUncertainty_t& u) {
  return {
      u.horizontalUncertainty, u.horizontalConfidence, u.verticalUncertainty,
      u.verticalConfidence};
}

TrpGeographicPosition position(const NG_RANAccessPointPosition_t& p) {
  return {
      false,
      p.latitudeSign,
      p.latitude,
      p.longitude,
      p.directionOfAltitude,
      p.altitude,
      p.uncertaintySemi_major,
      p.uncertaintySemi_minor,
      p.orientationOfMajorAxis,
      p.uncertaintyAltitude,
      p.confidence,
      p.confidence};
}

TrpGeographicPosition position(
    const NGRANHighAccuracyAccessPointPosition_t& p) {
  return {
      true,
      0,
      p.latitude,
      p.longitude,
      0,
      p.altitude,
      p.uncertaintySemi_major,
      p.uncertaintySemi_minor,
      p.orientationOfMajorAxis,
      p.uncertaintyAltitude,
      p.horizontalConfidence,
      p.verticalConfidence};
}

std::vector<bool> muting_pattern(const DL_PRSMutingPattern_t& p) {
  const BIT_STRING_t* bits = nullptr;
  switch (p.present) {
    case DL_PRSMutingPattern_PR_two:
      bits = &p.choice.two;
      break;
    case DL_PRSMutingPattern_PR_four:
      bits = &p.choice.four;
      break;
    case DL_PRSMutingPattern_PR_six:
      bits = &p.choice.six;
      break;
    case DL_PRSMutingPattern_PR_eight:
      bits = &p.choice.eight;
      break;
    case DL_PRSMutingPattern_PR_sixteen:
      bits = &p.choice.sixteen;
      break;
    case DL_PRSMutingPattern_PR_thirty_two:
      bits = &p.choice.thirty_two;
      break;
    default:
      throw std::invalid_argument("unsupported PRS muting pattern");
  }
  std::vector<bool> result;
  for (size_t i = 0; i < bits->size * 8 - bits->bits_unused; ++i)
    result.push_back((bits->buf[i / 8] >> (7 - i % 8)) & 1);
  return result;
}

std::vector<TrpPrsResourceSet> prs_configuration(
    const PRSConfiguration_t& config, bool& extensions) {
  check_list(config.pRSResourceSet_List.list, 8, "PRS resource set");
  extensions |= config.iE_Extensions != nullptr;
  std::vector<TrpPrsResourceSet> sets;
  std::set<long> set_ids;
  for (int i = 0; i < config.pRSResourceSet_List.list.count; ++i) {
    const auto& s = *config.pRSResourceSet_List.list.array[i];
    if (!set_ids.insert(s.pRSResourceSetID).second)
      throw std::invalid_argument("duplicate PRS resource set ID");
    TrpPrsResourceSet out{};
    out.id                 = s.pRSResourceSetID;
    out.subcarrier_spacing = s.subcarrierSpacing;
    out.bandwidth          = s.pRSbandwidth;
    out.start_prb          = s.startPRB;
    out.point_a            = s.pointA;
    out.comb_size          = s.combSize;
    out.cyclic_prefix      = s.cPType;
    out.periodicity        = s.resourceSetPeriodicity;
    out.slot_offset        = s.resourceSetSlotOffset;
    out.repetition_factor  = s.resourceRepetitionFactor;
    out.time_gap           = s.resourceTimeGap;
    out.number_of_symbols  = s.resourceNumberofSymbols;
    out.transmit_power     = s.pRSResourceTransmitPower;
    extensions |= s.iE_Extensions != nullptr;
    if (s.pRSMuting) {
      const auto& m = *s.pRSMuting;
      out.muting.emplace();
      extensions |= m.iE_Extensions != nullptr;
      if (m.pRSMutingOption1) {
        out.muting->option1 = muting_pattern(m.pRSMutingOption1->mutingPattern);
        out.muting->bit_repetition_factor =
            m.pRSMutingOption1->mutingBitRepetitionFactor;
        extensions |= m.pRSMutingOption1->iE_Extensions != nullptr;
      }
      if (m.pRSMutingOption2) {
        out.muting->option2 = muting_pattern(m.pRSMutingOption2->mutingPattern);
        extensions |= m.pRSMutingOption2->iE_Extensions != nullptr;
      }
    }
    check_list(s.pRSResource_List.list, 64, "PRS resource");
    std::set<long> resource_ids;
    for (int k = 0; k < s.pRSResource_List.list.count; ++k) {
      const auto& r = *s.pRSResource_List.list.array[k];
      if (!resource_ids.insert(r.pRSResourceID).second)
        throw std::invalid_argument("duplicate PRS resource ID");
      TrpPrsResource resource{
          r.pRSResourceID,      r.sequenceID,           r.rEOffset,
          r.resourceSlotOffset, r.resourceSymbolOffset, {}};
      extensions |= r.iE_Extensions != nullptr;
      if (r.qCLInfo) {
        switch (r.qCLInfo->present) {
          case PRSResource_QCLInfo_PR_qCLSourceSSB: {
            const auto& q = *r.qCLInfo->choice.qCLSourceSSB;
            TrpQclSsb ssb{q.pCI_NR, std::nullopt};
            if (q.sSB_Index) ssb.ssb_index = *q.sSB_Index;
            resource.qcl = ssb;
            extensions |= q.iE_Extensions != nullptr;
          } break;
          case PRSResource_QCLInfo_PR_qCLSourcePRS: {
            const auto& q = *r.qCLInfo->choice.qCLSourcePRS;
            TrpQclPrs prs{q.qCLSourcePRSResourceSetID, std::nullopt};
            if (q.qCLSourcePRSResourceID)
              prs.resource_id = *q.qCLSourcePRSResourceID;
            resource.qcl = prs;
            extensions |= q.iE_Extensions != nullptr;
          } break;
          default:
            extensions = true;
            break;
        }
      }
      out.resources.push_back(std::move(resource));
    }
    sets.push_back(std::move(out));
  }
  return sets;
}

void coordinates(const GeographicalCoordinates_t& geo, Trp& out) {
  out.has_unmapped_extensions |=
      geo.iE_Extensions != nullptr || geo.dLPRSResourceCoordinates != nullptr;
  const auto& def = geo.tRPPositionDefinitionType;
  if (def.present == TRPPositionDefinitionType_PR_direct) {
    const auto& d = *def.choice.direct;
    out.has_unmapped_extensions |= d.iE_extensions != nullptr;
    if (d.accuracy.present == TRPPositionDirectAccuracy_PR_tRPPosition) {
      const auto& p       = *d.accuracy.choice.tRPPosition;
      out.direct_position = position(p);
      out.has_unmapped_extensions |= p.iE_Extensions != nullptr;
    } else if (
        d.accuracy.present == TRPPositionDirectAccuracy_PR_tRPHAposition) {
      const auto& p       = *d.accuracy.choice.tRPHAposition;
      out.direct_position = position(p);
      out.has_unmapped_extensions |= p.iE_Extensions != nullptr;
    } else {
      out.has_unmapped_extensions = true;
    }
    return;
  }
  if (def.present != TRPPositionDefinitionType_PR_referenced) {
    out.has_unmapped_extensions = true;
    return;
  }
  const auto& r = *def.choice.referenced;
  out.has_unmapped_extensions |= r.iE_extensions != nullptr;
  switch (r.referencePoint.present) {
    case ReferencePoint_PR_relativeCoordinateID:
      out.relativeCoordinateID = r.referencePoint.choice.relativeCoordinateID;
      break;
    case ReferencePoint_PR_referencePointCoordinate: {
      const auto& p = *r.referencePoint.choice.referencePointCoordinate;
      out.reference_position = position(p);
      out.has_unmapped_extensions |= p.iE_Extensions != nullptr;
    } break;
    case ReferencePoint_PR_referencePointCoordinateHA: {
      const auto& p = *r.referencePoint.choice.referencePointCoordinateHA;
      out.reference_position = position(p);
      out.has_unmapped_extensions |= p.iE_Extensions != nullptr;
    } break;
    default:
      out.has_unmapped_extensions = true;
      break;
  }
  switch (r.referencePointType.present) {
    case TRPReferencePointType_PR_tRPPositionRelativeCartesian: {
      const auto& p = *r.referencePointType.choice.tRPPositionRelativeCartesian;
      out.relativeCartesianLocation = {
          p.xYZunit, p.xvalue, p.yvalue, p.zvalue,
          uncertainty(p.locationUncertainty)};
      out.has_unmapped_extensions |=
          p.iE_Extensions != nullptr ||
          p.locationUncertainty.iE_Extensions != nullptr;
    } break;
    case TRPReferencePointType_PR_tRPPositionRelativeGeodetic: {
      const auto& p = *r.referencePointType.choice.tRPPositionRelativeGeodetic;
      out.relative_geodetic_location = {
          p.milli_Arc_SecondUnits, p.heightUnits,
          p.deltaLatitude,         p.deltaLongitude,
          p.deltaHeight,           uncertainty(p.locationUncertainty)};
      out.has_unmapped_extensions |=
          p.iE_extensions != nullptr ||
          p.locationUncertainty.iE_Extensions != nullptr;
    } break;
    default:
      out.has_unmapped_extensions = true;
      break;
  }
}

}  // namespace

Trp parse_trp_information(const TRPInformation& information) {
  check_list(
      information.tRPInformationTypeResponseList.list, 64, "TRP information");
  char error[512]{};
  size_t size = sizeof(error);
  if (asn_check_constraints(
          &asn_DEF_TRPInformation, &information, error, &size))
    throw std::invalid_argument(
        std::string("invalid TRP information: ") + error);

  Trp out;
  out.id                      = information.tRP_ID;
  out.received_at             = std::chrono::system_clock::now();
  out.has_unmapped_extensions = information.iE_Extensions != nullptr;
  std::set<int> types;
  const auto& list = information.tRPInformationTypeResponseList.list;
  for (int i = 0; i < list.count; ++i) {
    const auto& item = *list.array[i];
    if (item.present != TRPInformationTypeResponseItem_PR_choice_extension &&
        !types.insert(item.present).second)
      throw std::invalid_argument("duplicate TRP information type");
    switch (item.present) {
      case TRPInformationTypeResponseItem_PR_cGI_NR: {
        const auto& cgi = *item.choice.cGI_NR;
        if (!cgi.pLMN_Identity.buf || cgi.pLMN_Identity.size != 3 ||
            !cgi.nRcellIdentifier.buf || cgi.nRcellIdentifier.size != 5 ||
            cgi.nRcellIdentifier.bits_unused != 4)
          throw std::invalid_argument("invalid TRP NCGI encoding");
        std::array<uint8_t, 3> plmn{};
        std::copy_n(cgi.pLMN_Identity.buf, plmn.size(), plmn.begin());
        out.plmn_identity = plmn;
        uint64_t nci      = 0;
        for (size_t j = 0; j < cgi.nRcellIdentifier.size; ++j)
          nci = (nci << 8) | cgi.nRcellIdentifier.buf[j];
        out.nr_cell_identity = nci >> cgi.nRcellIdentifier.bits_unused;
        out.has_unmapped_extensions |= cgi.iE_Extensions != nullptr;
      } break;
      case TRPInformationTypeResponseItem_PR_pCI_NR:
        out.pci = item.choice.pCI_NR;
        break;
      case TRPInformationTypeResponseItem_PR_aRFCN:
        out.reported_arfcn = item.choice.aRFCN;
        break;
      case TRPInformationTypeResponseItem_PR_pRSConfiguration:
        out.prs = prs_configuration(
            *item.choice.pRSConfiguration, out.has_unmapped_extensions);
        break;
      case TRPInformationTypeResponseItem_PR_sFNInitialisationTime: {
        const auto& time = item.choice.sFNInitialisationTime;
        if (!time.buf || time.size != 8 || time.bits_unused != 0)
          throw std::invalid_argument(
              "invalid SFN initialization time encoding");
        std::array<uint8_t, 8> bytes{};
        std::copy_n(time.buf, bytes.size(), bytes.begin());
        out.sfn_initialization_time = bytes;
      } break;
      case TRPInformationTypeResponseItem_PR_geographicalCoordinates:
        coordinates(*item.choice.geographicalCoordinates, out);
        break;
      default:
        out.unhandled_information_types.push_back(item.present);
        break;
    }
  }
  return out;
}

std::vector<long> trp_information_request_types(bool include_prs) {
  std::vector<long> types{
      TRPInformationTypeItem_nG_RAN_CGI, TRPInformationTypeItem_geoCoord};
  if (include_prs) {
    types.push_back(TRPInformationTypeItem_nrPCI);
    types.push_back(TRPInformationTypeItem_arfcn);
    types.push_back(TRPInformationTypeItem_pRSConfig);
  }
  return types;
}

}  // namespace oai::lmf::app
