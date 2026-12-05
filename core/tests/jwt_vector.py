#!/usr/bin/env python3
"""Independent stdlib HS256 vector generator (public dummy credentials)."""
import base64, hashlib, hmac, json, sys
b64 = lambda b: base64.urlsafe_b64encode(b).decode().rstrip('=')
header = {'alg': 'HS256', 'typ': 'JWT'}
payload = {'appKey':'test-client', 'sdkKey':'test-client', 'mn':'123456789',
           'role':0, 'iat':1700000000, 'exp':1700007200, 'tokenExp':1700007200}
if '--native' in sys.argv:
    payload.pop('mn')
    payload.pop('role')
content = '.'.join(b64(json.dumps(v,separators=(',',':')).encode()) for v in (header,payload))
print(content+'.'+b64(hmac.new(b'test-secret',content.encode(),hashlib.sha256).digest()))
