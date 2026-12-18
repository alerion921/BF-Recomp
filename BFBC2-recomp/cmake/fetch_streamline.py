"""Fetches the parts of NVIDIA Streamline SDK v2.14.16 (github.com/NVIDIA-RTX/Streamline)
that DLSS Frame Generation needs: the headers and the signed x64 runtime
(sl.interposer, sl.common, sl.dlss_g, sl.reflex, sl.pcl, nvngx_dlssg). Only
those members are read from the 276 MB release archive, with HTTP range
requests, and each one is checked against its SHA-256. Not kept in this repo:
NVIDIA's licence covers redistribution with the game, not an open repository.

  python cmake/fetch_streamline.py --to <dir> [--print-hashes]
"""
import hashlib
import os
import struct
import sys
import urllib.request
import zlib

TAG = 'v2.14.16'
URL = ('https://github.com/NVIDIA-RTX/Streamline/releases/download/' + TAG +
       '/streamline-sdk-' + TAG + '.zip')
ARCHIVE_SIZE = 276016170
# (member in the archive, path here, SHA-256)
FILES = [
    ('include/sl.h', 'include/sl.h',
     'e1e81a7428d15b30db37587e9469bd68a56d630d820a4accec0aee3b17e157dd'),
    ('include/sl_appidentity.h', 'include/sl_appidentity.h',
     '1337385ac9867d66fa6beb34c750e79aaf25a74a156a47e83f24937299dade87'),
    ('include/sl_consts.h', 'include/sl_consts.h',
     '17de74afda2cb96204ff380464bed926f660d92015fe0304dff4e329509c88b9'),
    ('include/sl_core_api.h', 'include/sl_core_api.h',
     '328dc3a2c1dee579c200ca97e2d5b1ec38c893be4ba2745ef5ad506af7172e81'),
    ('include/sl_core_types.h', 'include/sl_core_types.h',
     'f420cb052ce14489fc9fa0d933c3ed81a010deb01fa13b1aa8d45da1c5ba3234'),
    ('include/sl_device_wrappers.h', 'include/sl_device_wrappers.h',
     'af7741305b1a468c3a83efaa2005ecd53d2ffd7aadb8ec6868c9dcb4a8a8e3a1'),
    ('include/sl_dlss_g.h', 'include/sl_dlss_g.h',
     '1fc18cbe004e280df1f787276d08a1b28b8a8c4c65856fbaa659f56dff6a915d'),
    ('include/sl_helpers.h', 'include/sl_helpers.h',
     '48629edbf25dfdb6444c91235fc278f0f9a5878243fae83204c5906ce9eacd8a'),
    ('include/sl_hooks.h', 'include/sl_hooks.h',
     'cfeff70a52e1cc012cf4c955a15cc9d0b290f7e084dcb3c0168a9af06ff8f122'),
    ('include/sl_matrix_helpers.h', 'include/sl_matrix_helpers.h',
     'a65758d85abba1e12845d266d7d5e36aaefa952383cdf093f3143cd6d8653341'),
    ('include/sl_pcl.h', 'include/sl_pcl.h',
     'f43c5135fc8d5349ccd345e424f8cf1f61953a9f17e9897204b0741a3ab7b0fb'),
    ('include/sl_reflex.h', 'include/sl_reflex.h',
     '3b623a1189e04a686384d224a58c4ad9974c4e6e3204077676f6ec529475164c'),
    ('include/sl_result.h', 'include/sl_result.h',
     '2a0f6c12863bdc00b38910a5ec85d1f083c5671ee817a920afe626ac2a9100f7'),
    ('include/sl_security.h', 'include/sl_security.h',
     'a36b1c20394402bee7ce738089a5a1305ff6e9dd9dd517566154ce834f7c32b4'),
    ('include/sl_struct.h', 'include/sl_struct.h',
     '28deda67ea1a74371dd4f33ff4842b7db03b2db007001da6db06f6982297928d'),
    ('include/sl_template.h', 'include/sl_template.h',
     'af2d4a61361f2603872dcb6edc86cc9e18912762a5c03e6a782ff39a8c3b871b'),
    ('include/sl_version.h', 'include/sl_version.h',
     '2a43f565b45a07d4a4259dc61038ec93a7fb8ce7cb3509ea1fbeeb217f9a1ce8'),
    ('bin/x64/sl.interposer.dll', 'bin/sl.interposer.dll',
     'b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf'),
    ('bin/x64/sl.common.dll', 'bin/sl.common.dll',
     '38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75'),
    ('bin/x64/sl.dlss_g.dll', 'bin/sl.dlss_g.dll',
     '3ed9538df724993bea8a050195a6a78b9c8c8a566d5b05ade477aab3c390e90f'),
    ('bin/x64/sl.reflex.dll', 'bin/sl.reflex.dll',
     '443577e869352436ff7ec8f4d9c90418d3e95368436ce219261e0f4f07a38122'),
    ('bin/x64/sl.pcl.dll', 'bin/sl.pcl.dll',
     '5698c38e722318681f215c9fe68e45b9bedd51378acc699d8eee26e961e57770'),
    ('bin/x64/nvngx_dlssg.dll', 'bin/nvngx_dlssg.dll',
     '8d59d49b36410dd6b62fef2503a5871d347415bd85d943fa0848563a95dd50c7'),
    ('license.txt', 'LICENSE.txt',
     '7b6f23e7d6f3ad6292f9308d2b42cdc3d82ae4e9b2abb55f230279d83bedd43d'),
]


def ranged(start, end):
    req = urllib.request.Request(URL, headers={'Range': 'bytes=%d-%d' % (start, end),
                                               'User-Agent': 'bf-recomp-fetch-streamline'})
    with urllib.request.urlopen(req, timeout=300) as r:
        data = r.read()
    if len(data) != end - start + 1:
        sys.exit('error: the server ignored the range request for ' + URL)
    return data


def directory():
    tail = ranged(ARCHIVE_SIZE - 65536, ARCHIVE_SIZE - 1)
    end = tail.rfind(b'PK\x05\x06')
    if end < 0:
        sys.exit('error: no zip directory in ' + URL)
    size, offset = struct.unpack('<II', tail[end + 12:end + 20])
    data = ranged(offset, offset + size - 1)
    members, p = {}, 0
    while p < len(data):
        (_, _, _, _, method, _, _, _, csize, usize, nlen, elen, clen, _, _, _,
         local) = struct.unpack('<IHHHHHHIIIHHHHHII', data[p:p + 46])
        name = data[p + 46:p + 46 + nlen].decode()
        members[name.lower()] = (method, csize, usize, local)
        p += 46 + nlen + elen + clen
    return members


def extract(info):
    method, csize, usize, local = info
    header = ranged(local, local + 29)
    nlen, elen = struct.unpack('<HH', header[26:30])
    start = local + 30 + nlen + elen
    raw = ranged(start, start + csize - 1)
    data = zlib.decompress(raw, -15) if method == 8 else raw
    if method not in (0, 8) or len(data) != usize:
        sys.exit('error: unsupported or damaged archive member')
    return data


def main():
    to = os.path.abspath(sys.argv[sys.argv.index('--to') + 1])
    print_hashes = '--print-hashes' in sys.argv
    pending = [f for f in FILES if print_hashes or not (
        os.path.isfile(os.path.join(to, f[1])) and
        hashlib.sha256(open(os.path.join(to, f[1]), 'rb').read()).hexdigest() == f[2])]
    if pending:
        members = directory()
    for remote, local, sha in pending:
        info = members.get(remote.lower())
        if not info:
            sys.exit('error: %s is not in %s' % (remote, URL))
        print('fetching', remote, flush=True)
        data = extract(info)
        got = hashlib.sha256(data).hexdigest()
        if print_hashes:
            print("    ('%s', '%s',\n     '%s')," % (remote, local, got))
        elif got != sha:
            sys.exit('error: %s is not the expected file (SHA-256 %s)' % (remote, got))
        dest = os.path.join(to, local)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest + '.part', 'wb') as f:
            f.write(data)
        os.replace(dest + '.part', dest)
    print('Streamline SDK', TAG, 'in', to)


if __name__ == '__main__':
    main()
