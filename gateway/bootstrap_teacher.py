"""Initialize the first teacher on the gateway host; never prints the PIN/token."""
import argparse
import getpass
import json
from urllib.request import Request, urlopen
from urllib.error import HTTPError
from urllib.parse import urlsplit

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name',required=True)
    parser.add_argument('--account',required=True)
    parser.add_argument('--base-url','--url',default='http://127.0.0.1:8000',
                        help='Gateway origin, e.g. http://127.0.0.1:8001 (default: %(default)s)')
    args=parser.parse_args()
    base_url=args.base_url.rstrip('/')
    parsed=urlsplit(base_url)
    if parsed.scheme not in ('http','https') or not parsed.netloc or parsed.path or parsed.query or parsed.fragment or parsed.username or parsed.password:
        parser.error('--base-url must be an HTTP(S) origin, e.g. http://127.0.0.1:8001')
    pin=getpass.getpass('New teacher PIN (6-12 digits): ')
    if not pin.isascii() or not pin.isdigit() or not 6<=len(pin)<=12:
        parser.error('Use 6-12 ASCII digits')
    if pin!=getpass.getpass('Repeat PIN: '): parser.error('PIN mismatch')
    body=json.dumps({'name':args.name,'account':args.account,'pin':pin,'role':'teacher'}).encode()
    request=Request(base_url+'/api/v1/accounts',data=body,headers={'Content-Type':'application/json'},method='POST')
    try:
        with urlopen(request,timeout=10) as response: response.read()
    except HTTPError as e:
        raise SystemExit(f'Initialization failed (HTTP {e.code}). If a teacher exists, sign in to create another teacher.')
    print('Teacher created. Sign in through the Web workbench. No credentials have been written to a file.')

if __name__=='__main__': main()
