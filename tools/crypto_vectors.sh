#!/bin/bash
# Make keys, signatures and a certificate chain with OpenSSL for crypto_test2.c,
# and write them as C arrays to build/cv/vectors.h.
set -e
D=build/cv
mkdir -p $D
cd $D
openssl ecparam -name prime256v1 -genkey -noout -out p256.pem 2>/dev/null
openssl ecparam -name secp384r1 -genkey -noout -out p384.pem 2>/dev/null
openssl ecparam -name prime256v1 -genkey -noout -out p256b.pem 2>/dev/null
openssl genrsa -out rsa2048.pem 2048 2>/dev/null
printf 'hello kestrel' > msg.txt
openssl dgst -sha256 -sign p256.pem -out p256.sig msg.txt
openssl dgst -sha384 -sign p384.pem -out p384.sig msg.txt
openssl dgst -sha256 -sign rsa2048.pem -out rsa.sig msg.txt
openssl dgst -sha256 -sign rsa2048.pem -sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:-1 -out rsapss.sig msg.txt
for k in p256 p384 p256b; do openssl ec -in $k.pem -text -noout 2>/dev/null > $k.txt; done
openssl rsa -in rsa2048.pem -text -noout 2>/dev/null > rsa.txt
openssl ec -in p256b.pem -pubout -out p256b.pub 2>/dev/null
openssl pkeyutl -derive -inkey p256.pem -peerkey p256b.pub -out ecdh.bin
openssl req -x509 -newkey rsa:4096 -nodes -keyout root.key -out root.pem -days 3650 -subj "/CN=Kestrel Test Root" \
    -addext "basicConstraints=critical,CA:true" -sha256 2>/dev/null
openssl ecparam -name secp384r1 -genkey -noout -out int.key 2>/dev/null
openssl req -new -key int.key -out int.csr -subj "/CN=Kestrel Test Intermediate" 2>/dev/null
printf "basicConstraints=critical,CA:true\n" > int.ext
openssl x509 -req -in int.csr -CA root.pem -CAkey root.key -CAcreateserial -out int.pem -days 3650 -sha384 -extfile int.ext 2>/dev/null
openssl ecparam -name prime256v1 -genkey -noout -out leaf.key 2>/dev/null
openssl req -new -key leaf.key -out leaf.csr -subj "/CN=test.kestrel" 2>/dev/null
printf "subjectAltName=DNS:test.kestrel,DNS:*.kestrel.local,IP:10.0.2.2\nbasicConstraints=CA:false\n" > leaf.ext
openssl x509 -req -in leaf.csr -CA int.pem -CAkey int.key -CAcreateserial -out leaf.pem -days 825 -sha256 -extfile leaf.ext 2>/dev/null
openssl genrsa -out leaf2.key 2048 2>/dev/null
openssl req -new -key leaf2.key -out leaf2.csr -subj "/CN=pss.kestrel" 2>/dev/null
printf "subjectAltName=DNS:pss.kestrel\n" > leaf2.ext
openssl x509 -req -in leaf2.csr -CA root.pem -CAkey root.key -CAcreateserial -out leaf2.pem -days 825 -sha256 \
    -sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:32 -extfile leaf2.ext 2>/dev/null
for f in leaf int root leaf2; do openssl x509 -in $f.pem -outform der -out $f.der; done
python3 - <<'PY'
import re
def blk(txt, name):
    m = re.search(name + r':\s*\n((?:\s+[0-9a-f:]+\n)+)', txt)
    return bytes.fromhex(re.sub(r'[\s:]', '', m.group(1)))
def arr(name, b):
    return 'static const unsigned char %s[] = {%s};\nstatic const unsigned %s_len = %d;\n' % (name, ','.join(str(x) for x in b), name, len(b))
out = []
for k in ['p256', 'p384', 'p256b']:
    t = open(k + '.txt').read()
    size = 32 if '256' in k else 48
    out.append(arr(k + '_priv', blk(t, 'priv')[-size:].rjust(size, b'\0')))
    out.append(arr(k + '_pub', blk(t, 'pub')))
out.append(arr('rsa_n', blk(open('rsa.txt').read(), 'modulus')))
out.append(arr('rsa_e', bytes([1, 0, 1])))
for f in ['p256.sig', 'p384.sig', 'rsa.sig', 'rsapss.sig', 'ecdh.bin', 'msg.txt', 'leaf.der', 'int.der', 'root.der', 'leaf2.der']:
    out.append(arr(f.replace('.', '_'), open(f, 'rb').read()))
pem = open('root.pem').read()
out.append('static const char root_pem[] = ' + ''.join('"%s\\n"\n' % line for line in pem.splitlines()) + ';\n')
open('vectors.h', 'w').write(''.join(out))
PY
