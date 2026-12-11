# Positioning assistance control

The LMF generates `posSibType6-1` and `posSibType6-2`, wraps each UPER payload in
`AssistanceDataSIBelement-r15`, and places the wrappers in an APER NRPPa
`ASSISTANCE INFORMATION CONTROL` message (TS 38.455 clauses 8.4.1 and 9.1.3.1).
The control operation is non-UE-associated and uses the existing AMF non-UE N2
transfer service with an explicit target CU for each transfer.

The local administration endpoint is available on both HTTP/1 and HTTP/2:

```text
POST /nlmf-loc/v1/assistance-information-control
```

This is an OAI administration extension, not a standardized Nlmf API. It uses
cached TRP information. `collect_trps: true` discovers TRPs when the cache is
empty; it does not force a refresh of an existing cache. Enable
`lmf.support_features.request_prs_info: yes` for PRS collection. Collection and
transmission currently require the LMF NF identity initialized by NRF
registration, as does the existing NRPPa transport.

## Start and dry run

The inspected OAI RAN branch does not report SFN timing or a geographic origin
for its Cartesian coordinate ID. Supply validated timing and geodetic inputs
explicitly. They must describe the intended broadcast coverage area, not only
one UE position. No synchronization or geographic conversion is inferred from
absent response fields.

Example request (replace IDs and deployment values before sending):

```json
{
  "action": "start",
  "send": false,
  "collect_trps": true,
  "target_gnb_ids": [17],
  "value_tag": 3,
  "periodicity_ms": 160,
  "reference_dl_prs_id": 12,
  "resource_arps_co_located": true,
  "reference_position": {
    "high_accuracy": false,
    "latitude_sign": 0,
    "latitude": 123,
    "longitude": 456,
    "altitude_direction": 0,
    "altitude": 50,
    "uncertainty_semi_major": 5,
    "uncertainty_semi_minor": 4,
    "orientation": 0,
    "uncertainty_altitude": 4,
    "horizontal_confidence": 90,
    "vertical_confidence": 90
  },
  "trps": [
    {
      "gnb_id": 17,
      "trp_id": 1,
      "dl_prs_id": 12,
      "prs_power_dbm": -10,
      "timing": {
        "sfn_offset": 0,
        "subframe_offset": 0,
        "expected_rstd": 0,
        "uncertainty": 0
      },
      "relative_location": {
        "angular_units": 2,
        "height_units": 2,
        "delta_latitude": 0,
        "delta_longitude": 0,
        "delta_height": 0
      }
    }
  ]
}
```

`reference_position` contains the encoded numeric fields of the standard or
high-accuracy ellipsoid position (TS 37.355 clause 6.4.3 / TS 23.032). Latitude
and longitude are encoded integers, not decimal degrees. With `high_accuracy:
false`, latitude sign and altitude direction are required, and horizontal and
vertical confidence must agree. With `high_accuracy: true`, latitude, longitude,
and altitude use the high-accuracy encoding; sign/direction fields are omitted.

`relative_location` contains TS 37.355 `RelativeLocation-r16` fine offsets,
relative to that reference. Angular units 0/1/2/3 mean 0.03/0.3/3/30 milliarcseconds;
height units 0/1/2 mean mm/cm/m. Fine offsets must be in -1024..1023. Coarse
offsets and automatic Cartesian-to-geodetic conversion are not implemented.
Source-coordinate uncertainty is omitted because the inspected RAN reports
placeholder accuracy values. Reference uncertainty must be supplied accurately.

Timing uses the LPP field encodings: SFN offset 0..1023, integer subframe offset
0..9, expected RSTD -3841..3841, and uncertainty 0..246. The reference TRP's four
timing fields must be zero. Supply neighbour search windows consistent with
transmission timing, geometry, coverage, and the frequency-dependent uncertainty
resolution defined in TS 37.355. Automatic expected-RSTD calculation is pending.

DL-PRS IDs are explicitly assigned in the request, allowing the same stable IDs
across updates and both payloads. NCGI, PCI, PRS frequency configuration, resources,
and resource-set configuration come from the cached response. The reported
ARFCN is intentionally not copied into LPP's optional CD-SSB ARFCN: the inspected
RAN supplies Point A there. PRS Point A is retained in the frequency-layer data.

Supply `prs_power_dbm` per TRP, or explicitly set `accept_reported_power: true`.
The inspected RAN reports fixed power 0 dBm, which must not be mistaken for a
calibrated deployment value. `resource_arps_co_located: true` declares that
resource-specific antenna locations can be omitted. Responses containing
unmapped extensions/ARP coordinates are rejected. SSB QCL requires an SSB index
from the response and `qcl_ssb_type` 0/1/2 (typeC/typeD/typeC-plus-typeD). PRS QCL
requires the response to identify the resource as well as the set.

`send: false` is the default. It returns payload, wrapper, and NRPPa hexadecimal
bytes without sending the control PDU. `collect_trps: true` still performs TRP
discovery; omit it for a wholly offline encoding operation using an existing
cache. Set `send: true` to request delivery through the AMF to the selected CUs.

```sh
curl -H 'Content-Type: application/json' --data-binary @assistance.json \
  http://LMF_HOST:LMF_PORT/nlmf-loc/v1/assistance-information-control
```

## Stop

Stopping does not replace assistance data and needs no timing or geographic
supplements. Targets must already be known in the TRP cache.

```json
{"action":"stop", "send":true, "target_gnb_ids":[17]}
```

## Results and limitations

- HTTP 200 / `state: encoded`: dry run; no control PDU sent.
- HTTP 202 / `state: amf_transfer_initiated`: the AMF accepted every transfer.
- HTTP 502 / `state: transfer_failure`: inspect each transfer result; some CUs
  may already have been sent the control PDU. Retrying is an explicit action.
- HTTP 400: invalid inputs or missing cached information; no control PDU sent.

AMF acceptance does not confirm CU processing or on-air broadcasting. NRPPa
Assistance Information Feedback is a separate RAN-initiated procedure; received
failures are logged without requiring a UE transaction mapping. Feedback is not
currently exposed as persistent per-CU delivery state.

At RAN revision `a30f98c7defaa5431dc6167dfe73f044a194d148` (`prs_mac_fapi`),
no CU Assistance Information Control handler was found. Its
`openair3/NRPPA/nrppa_gNB_decoder.c` also calls `AssertFatal` for unsupported
initiating procedures, including procedure 7. Keep control requests in dry-run
mode for that unmodified revision. Receiver decoding/handling, F1AP forwarding,
DU scheduling, and UE broadcast reception require RAN work and integration
validation. This implementation supplies the LMF sender; transmission testing
uses an isolated mock AMF rather than that CU.

Up to four frequency layers, 64 TRPs per layer, and two PRS resource sets per
TRP per layer are supported. Each posSIB occupies a separate NRPPa SI entry.
Wrappers above 2048 bytes are rejected; ciphering and segmentation are pending.
The operator supplies value tags 0..63 and must advance them when the relevant
assistance content changes. Expiry is omitted in this version.

## Verification

```sh
cmake -S tests/trp -B /tmp/lmf-trp-tests -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/lmf-trp-tests --parallel
ctest --test-dir /tmp/lmf-trp-tests --output-on-failure
```

The tests exercise both LPP and NRPPa in one process, matching identities and
payload bytes across UPER and APER layers. The common asn1c runtime is shared;
LPP's distinct `ResponseTime` descriptor is renamed privately to avoid resolving
it to NRPPa's incompatible type.

For independent UPER verification, install `asn1tools` in a temporary Python
environment and run:

```sh
/tmp/lmf-trp-tests/assistance_test /tmp/lmf-possib
python tests/trp/verify_uper.py /tmp/lmf-possib
```

Finish with the full Docker build and offline image check in [BUILD.md](../BUILD.md).
