# SPDX-License-Identifier: MPL-2.0
# CPM Package Lock
# This file should be committed to version control

# Emu68 devicetree.resource
CPMDeclarePackage(devicetree.resource
  GIT_TAG 84fe330ef7a975407008ab3652f08fd4e96e0786
  GITHUB_REPOSITORY AmigaPorts/devicetree.resource
  EXCLUDE_FROM_ALL YES
)

# emu68-common 3.0 headers, under the MPL-2.0 option
CPMDeclarePackage(emu68-common
  GIT_TAG 6370f1722dca6f959e3e53c92541b5d620e463f1
  GITHUB_REPOSITORY rondoval/emu68-common
  DOWNLOAD_ONLY YES
)
