# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
PKG_NAME:=zx-uboot
PKG_VERSION:=0.1
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
include $(INCLUDE_DIR)/package.mk

define Package/zx-uboot
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=SG350H minimal u-boot-style recovery (web)
  DEPENDS:=+busybox +uhttpd +mtd +nand-utils +ubi-utils 
endef
define Package/zx-uboot/description
  Minimal recovery layer: web flash page + CGI backend, entered by holding RESET.
endef
define Build/Compile
endef
define Package/zx-uboot/install
	$(INSTALL_DIR) $(1)/www/cgi-bin
	$(INSTALL_DATA) ./files/www/index.html $(1)/www/index.html
	$(INSTALL_BIN) ./files/www/cgi-bin/recovery $(1)/www/cgi-bin/recovery
endef
$(eval $(call BuildPackage,zx-uboot))
