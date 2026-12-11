# SPDX-License-Identifier: LicenseRef-CSSL-1.0
"""Independent wire verification; requires asn1tools in a test environment.

Run assistance_test /tmp/lmf-possib first, then:
  python tests/trp/verify_uper.py /tmp/lmf-possib
"""
import sys
from pathlib import Path
import asn1tools

root = Path(__file__).resolve().parents[2]
codec = asn1tools.compile_files(str(root / "src/37355-g60.asn"), "uper")
prefix = sys.argv[1]
values = []
for subtype, name in [(1, "NR-DL-PRS-AssistanceData-r16"),
                      (2, "NR-UEB-TRP-LocationData-r16")]:
    data = Path(f"{prefix}-6-{subtype}.bin").read_bytes()
    wrapped = Path(f"{prefix}-6-{subtype}-wrapped.bin").read_bytes()
    decoded = codec.decode(name, data)
    wrapper = codec.decode("AssistanceDataSIBelement-r15", wrapped)
    assert wrapper["assistanceDataElement-r15"] == data
    assert wrapper["valueTag-r15"] == 3
    assert codec.encode(name, decoded) == data
    assert codec.encode("AssistanceDataSIBelement-r15", wrapper) == wrapped
    values.append(decoded)
prs = values[0]
assert prs["nr-DL-PRS-ReferenceInfo-r16"]["dl-PRS-ID-r16"] == 12
trps = prs["nr-DL-PRS-AssistanceDataList-r16"][0]["nr-DL-PRS-AssistanceDataPerFreq-r16"]
assert [t["dl-PRS-ID-r16"] for t in trps] == [12, 13]
assert trps[1]["nr-DL-PRS-ExpectedRSTD-r16"] == -30
resource_set = trps[1]["nr-DL-PRS-Info-r16"]["nr-DL-PRS-ResourceSetList-r16"][0]
assert resource_set["dl-PRS-Periodicity-and-ResourceSetSlotOffset-r16"] == ("scs30-r16", ("n20-r16", 1))
locations = values[1]["nr-trp-LocationInfo-r16"][0]["trp-LocationInfoList-r16"]
assert [t["dl-PRS-ID-r16"] for t in locations] == [12, 13]
assert locations[1]["trp-Location-r16"]["delta-latitude-r16"]["delta-Latitude-r16"] == -100
print("Independent posSIB UPER decode and exact re-encode passed")
