#!/usr/bin/env bash
# Gerbera - https://gerbera.io/
#
# debian/releases/forky.sh - this file is part of Gerbera.
#
# Copyright (C) 2026 Gerbera Contributors
#
# Gerbera is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License version 2
# as published by the Free Software Foundation.
#
# Gerbera is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# NU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with Gerbera.  If not, see <http://www.gnu.org/licenses/>.
#
# $Id$

echo "Loading functions for ${lsb_codename}"

function install-deb-s3() {
  sudo apt-get install -y ruby gpg
  # sudo gem install aws-sdk-core -v 3.268.0
  # sudo gem install aws-sdk-s3 -v 1.242.0
  sudo gem install deb-s3
}

