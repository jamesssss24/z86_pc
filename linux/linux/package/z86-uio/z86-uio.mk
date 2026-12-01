################################################################################
#
# z86-uio
#
################################################################################

Z86_UIO_VERSION = 1.0
Z86_UIO_SITE = $(BR2_EXTERNAL_Z86_PATH)/../kernel
Z86_UIO_SITE_METHOD = local
Z86_UIO_LICENSE = GPL-2.0
Z86_UIO_MODULE_MAKE_OPTS = ccflags-y="-I$(BR2_EXTERNAL_Z86_PATH)/../include"

$(eval $(kernel-module))
$(eval $(generic-package))
