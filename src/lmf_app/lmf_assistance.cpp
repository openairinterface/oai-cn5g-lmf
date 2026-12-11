/* SPDX-License-Identifier: LicenseRef-CSSL-1.0 */
#include <functional>
#include <limits>
#include <set>
#include <stdexcept>

#include "../positioning/positioning_assistance.hpp"
#include "ProcedureCode.h"
#include "lmf_app.hpp"

namespace oai::lmf::app {
namespace {
long integer(const nlohmann::json& object, const char* key) {
  const auto& value = object.at(key);
  if (!value.is_number_integer() ||
      (value.is_number_unsigned() &&
       value.get<uint64_t>() >
           static_cast<uint64_t>(std::numeric_limits<long>::max())))
    throw std::invalid_argument(
        std::string(key) + " must be a representable integer");
  return value.get<long>();
}
std::string hex(const std::vector<uint8_t>& bytes) {
  const char* digits = "0123456789abcdef";
  std::string result;
  for (auto byte : bytes) {
    result += digits[byte >> 4];
    result += digits[byte & 15];
  }
  return result;
}
TrpGeographicPosition reference(const nlohmann::json& j) {
  TrpGeographicPosition p{};
  p.high_accuracy = j.at("high_accuracy").get<bool>();
  p.latitude      = integer(j, "latitude");
  p.longitude     = integer(j, "longitude");
  p.altitude      = integer(j, "altitude");
  if (!p.high_accuracy) {
    p.latitude_sign      = integer(j, "latitude_sign");
    p.altitude_direction = integer(j, "altitude_direction");
  }
  p.uncertainty_semi_major = integer(j, "uncertainty_semi_major");
  p.uncertainty_semi_minor = integer(j, "uncertainty_semi_minor");
  p.orientation            = integer(j, "orientation");
  p.uncertainty_altitude   = integer(j, "uncertainty_altitude");
  p.horizontal_confidence  = integer(j, "horizontal_confidence");
  p.vertical_confidence    = integer(j, "vertical_confidence");
  return p;
}
}  // namespace

nlohmann::json lmf_app::handle_assistance_control(
    const nlohmann::json& request) {
  std::unique_lock operation(assistance_control_mutex);
  const auto action = request.at("action").get<std::string>();
  if (action != "start" && action != "stop")
    throw std::invalid_argument("action must be start or stop");
  const bool start    = action == "start";
  const bool send     = request.value("send", false);
  const auto& targets = request.at("target_gnb_ids");
  if (!targets.is_array() || targets.empty() || targets.size() > 256)
    throw std::invalid_argument("target_gnb_ids must contain 1..256 gNB IDs");
  const std::string context_id = "positioning-assistance-control";
  const auto ctx               = create_lmf_context(context_id);
  auto cleanup = std::unique_ptr<void, std::function<void(void*)>>(
      this, [this, context_id](void*) { del_supi_2_context(context_id); });
  if (request.value("collect_trps", false)) {
    if (!lmf_cfg.request_prs_info)
      throw std::invalid_argument(
          "enable request_prs_info before collecting PRS data");
    create_non_ue_subscription();
    trp_information(ctx);
  }
  std::map<GnbId, Gnb> snapshot;
  {
    std::scoped_lock lock(cv_m_gnb);
    snapshot = gnb;
  }
  std::vector<GnbId> target_ids;
  std::set<GnbId> unique;
  for (const auto& target : targets) {
    const auto id = integer(nlohmann::json{{"id", target}}, "id");
    if (id < 0 || !snapshot.count(id) || !unique.insert(id).second)
      throw std::invalid_argument(
          "target gNB missing from TRP cache or duplicated");
    target_ids.push_back(id);
  }
  PositioningAssistance input{};
  input.periodicity_ms = 80;
  std::vector<EncodedPosSib> sibs;
  if (start) {
    input.value_tag           = integer(request, "value_tag");
    input.reference_dl_prs_id = integer(request, "reference_dl_prs_id");
    const auto period         = integer(request, "periodicity_ms");
    if (period > 5120 || period < 80)
      throw std::invalid_argument("invalid periodicity_ms");
    input.periodicity_ms = period;
    input.reference      = reference(request.at("reference_position"));
    if (!request.at("resource_arps_co_located").get<bool>())
      throw std::invalid_argument(
          "resource-specific antenna locations are not yet supported");
    const auto& trps = request.at("trps");
    if (!trps.is_array() || trps.empty() || trps.size() > 256)
      throw std::invalid_argument("trps must contain 1..256 entries");
    for (const auto& entry : trps) {
      const auto node = integer(entry, "gnb_id");
      const auto id   = integer(entry, "trp_id");
      if (node < 0 || !snapshot.count(node) || !snapshot.at(node).trp.count(id))
        throw std::invalid_argument("source TRP not present in cache");
      const auto& time = entry.at("timing");
      const auto& loc  = entry.at("relative_location");
      AssistanceTrp t{
          static_cast<uint64_t>(node),
          snapshot.at(node).trp.at(id),
          integer(entry, "dl_prs_id"),
          {integer(time, "sfn_offset"), integer(time, "subframe_offset"),
           integer(time, "expected_rstd"), integer(time, "uncertainty")},
          {integer(loc, "angular_units"),
           integer(loc, "height_units"),
           integer(loc, "delta_latitude"),
           integer(loc, "delta_longitude"),
           integer(loc, "delta_height"),
           {}},
          std::nullopt,
          std::nullopt};
      if (entry.contains("prs_power_dbm"))
        t.power_dbm = integer(entry, "prs_power_dbm");
      else if (!entry.value("accept_reported_power", false))
        throw std::invalid_argument(
            "supply prs_power_dbm or explicitly accept_reported_power");
      if (entry.contains("qcl_ssb_type"))
        t.qcl_ssb_type = integer(entry, "qcl_ssb_type");
      input.trps.push_back(std::move(t));
    }
    sibs = encode_positioning_assistance(input);
  }
  // Prepare all PDUs before sending any of them. A class-2 control operation
  // does not retain transaction-to-UE mappings or await a successfulOutcome.
  struct Prepared {
    GnbId target;
    long id;
    AssistanceControl pdu;
    std::vector<uint8_t> bytes;
  };
  std::vector<Prepared> prepared;
  std::vector<long> ids;
  auto release_ids = std::unique_ptr<void, std::function<void(void*)>>(
      this, [this, &ids](void*) {
        for (auto id : ids) nrppa_tid_gen.free_uid(id);
      });
  for (const auto node : target_ids) {
    const auto id = nrppa_tid_gen.get_uid();
    ids.push_back(id);
    auto pdu   = make_assistance_control(id, start, input.periodicity_ms, sibs);
    auto bytes = encode_assistance_control(*pdu);
    prepared.push_back({node, id, std::move(pdu), std::move(bytes)});
  }
  nlohmann::json result{
      {"action", action},
      {"state", send ? "amf_transfer_initiated" : "encoded"},
      {"transfers", nlohmann::json::array()},
      {"pos_sibs", nlohmann::json::array()}};
  for (const auto& sib : sibs)
    result["pos_sibs"].push_back(
        {{"type", sib.subtype == 1 ? "posSibType6-1" : "posSibType6-2"},
         {"payload_hex", hex(sib.payload)},
         {"wrapped_hex", hex(sib.wrapped)}});
  bool failed = false;
  for (auto& item : prepared) {
    nlohmann::json transfer{
        {"gnb_id", item.target},
        {"transaction_id", item.id},
        {"nrppa_hex", hex(item.bytes)},
        {"state", "encoded"}};
    if (send) {
      try {
        ctx->non_ue_n2_message_transfer(
            share_nrppa_pdu(item.pdu.release()), item.id,
            ProcedureCode_id_assistanceInformationControl,
            {snapshot.at(item.target).ncgi}, nullptr, false);
        transfer["state"] = "amf_transfer_initiated";
      } catch (const std::exception& error) {
        transfer["state"] = "failed";
        transfer["error"] = error.what();
        failed            = true;
      }
    }
    result["transfers"].push_back(std::move(transfer));
  }
  if (failed) result["state"] = "transfer_failure";
  return result;
}
}  // namespace oai::lmf::app
