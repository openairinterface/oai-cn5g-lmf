<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Building the LMF Docker image

Run the commands below from the repository root. Docker must be running, and
the build needs network access to download the base image and dependencies.
The macOS archive workaround also requires Python 3.

## Initialize the build dependencies

```sh
git submodule update --init --recursive build/common-build src/common-src
```

These are the two submodules required by the Docker build. The CI submodule is
not needed to build the image locally.

## Build on a case-sensitive filesystem

The Ubuntu Dockerfile installs the dependencies, compiles the LMF, and packages
the executable and runtime libraries:

```sh
docker build \
  --progress=plain \
  --target oai-lmf \
  --tag oai-lmf:local \
  --file docker/Dockerfile.lmf.ubuntu \
  .
```

Docker builds for the host's default platform. On an Apple Silicon Mac this is
normally `linux/arm64`. To target an x86-64 deployment, add
`--platform linux/amd64`; this may require emulation on an ARM host.

The builder defaults to four parallel compiler jobs to limit memory use. Add
`--build-arg BUILD_JOBS=2` to either build command to reduce parallelism further,
or increase the value when more memory is available.

## Build on macOS with a case-insensitive filesystem

The common-source submodule contains different files whose names differ only
in capitalization, including:

- `model/PDUSessionInformation.h` and `model/PduSessionInformation.h`
- `model/NFStatus.h` and `model/NfStatus.h`
- The corresponding `.cpp` files for both pairs.

A case-insensitive filesystem cannot represent both versions of each pair.
The checkout can therefore appear modified immediately after initialization,
and a normal Docker directory context contains an incomplete source tree. One
observed build failure was:

```text
fatal error: PDUSessionInformation.h: No such file or directory
```

Create a compressed tar build context instead. The script below copies the
main working tree, including local edits, and exports both build submodules
directly from Git using `git archive HEAD`. Git stores both filenames, and tar
preserves them without extracting them onto the Mac filesystem. Docker then
extracts the archive inside its case-sensitive Linux environment.

The submodule contents come from each submodule's current `HEAD`; local edits
and untracked files inside those submodules are excluded. The main working
tree's files are included, except Git metadata and the replaced submodule
directories. Docker still applies the repository's `.dockerignore`.

```sh
python3 - <<'PY'
import io
import subprocess
import tarfile
from pathlib import Path

root = Path.cwd()
submodules = ("build/common-build", "src/common-src")
context = Path("/tmp/oai-lmf-build-context.tar.gz")

def keep_working_tree_file(info):
    name = info.name.removeprefix("./")
    if ".git" in Path(name).parts or name in submodules:
        return None
    return info

with tarfile.open(context, "w:gz") as archive:
    for entry in root.iterdir():
        archive.add(
            entry,
            arcname=entry.name,
            filter=keep_working_tree_file,
        )

    for submodule in submodules:
        data = subprocess.check_output(
            ["git", "-C", str(root / submodule), "archive", "HEAD"]
        )
        with tarfile.open(fileobj=io.BytesIO(data)) as source:
            for info in source:
                content = source.extractfile(info) if info.isfile() else None
                info.name = submodule + "/" + info.name
                archive.addfile(info, content)

print(context)
PY

docker build \
  --progress=plain \
  --target oai-lmf \
  --tag oai-lmf:local \
  --file docker/Dockerfile.lmf.ubuntu \
  - < /tmp/oai-lmf-build-context.tar.gz
```

Use the compressed `.tar.gz` archive: with the Docker version used to validate
this workflow, the uncompressed Python-generated tar was interpreted as a
Dockerfile and rejected with `ambiguous Dockerfile source`.

Regenerate the archive after changing source files. This workaround fixes the
Docker build context; it does not repair the local case-insensitive checkout.
A checkout on a case-sensitive filesystem is another option.

## Verify the image

Check that the packaged executable loads and prints its help without needing
network access:

```sh
docker run --rm --network none \
  --entrypoint /openair-lmf/bin/oai_lmf \
  oai-lmf:local --help
```

This checks executable loading and shared-library availability. It does not
test positioning procedures or connectivity to an AMF or gNB.

The archive workflow was validated with the full Ubuntu image build and the
help command on `linux/arm64`, using Docker Desktop on macOS.
