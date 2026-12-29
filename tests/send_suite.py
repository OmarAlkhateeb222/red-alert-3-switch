"""Send the verified suite to one explicitly selected Homebrew Menu NetLoader."""
import argparse
import hashlib
from ipaddress import IPv4Address, IPv4Network
import os
from pathlib import Path
import subprocess

root=Path(__file__).resolve().parents[1]
suite=root / "out/ra3-test-suite.nro"
depth=root / "out/owner-en-es/ra3-depth-test.nro"
toolchain=Path(os.getenv("DEVKITPRO",root.parent / "deps/dkp/opt/devkitpro"))
tool=toolchain / "tools/bin" / ("nxlink.exe" if os.name=="nt" else "nxlink")


def command(address, digest, binary=suite):
    ip=IPv4Address(address)
    if not any(ip in IPv4Network(subnet) for subnet in ("10.0.0.0/8","172.16.0.0/12","192.168.0.0/16")):
        raise ValueError("Use the Switch's private IPv4 address on your LAN.")
    prefix="ra3-depth-" if binary==depth else "ra3-suite-"
    return [str(tool),"-a",str(ip),"-p",prefix+digest[:12].lower()+".nro",binary.name]


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check",action="store_true",help="Check the file and local tool without sending")
    parser.add_argument("--depth",action="store_true",help="Select the private RA3 Depth Test instead of the original suite")
    parser.add_argument("--ip",help="Switch IPv4 address shown by NetLoader")
    args=parser.parse_args()
    binary=depth if args.depth else suite
    digest=hashlib.sha256(binary.read_bytes()).hexdigest().upper()
    if digest!=binary.with_suffix(".sha256").read_text(encoding="ascii").strip():
        raise SystemExit(f"{binary.name} changed after packaging. Verify and repackage it before sending.")
    help_text=subprocess.run([tool,"--help"],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,
                             text=True,timeout=10).stdout
    if "--address" not in help_text or "--path" not in help_text:
        raise SystemExit("Missing nxlink address or destination option.")
    if args.check:
        print(f"Verified {binary.name} and nxlink options. Nothing sent.")
        return
    print("Open the Homebrew Menu and press Y on your trusted local network.")
    address=args.ip or input("Enter the Switch IPv4 address to send and launch, or press Enter to cancel. ").strip()
    if not address:
        print("Cancelled. Nothing sent.")
        return
    try:
        argv=command(address,digest,binary)
    except ValueError as error:
        raise SystemExit(str(error))
    result=subprocess.run(argv,cwd=binary.parent)
    if result.returncode:
        raise SystemExit("nxlink could not finish. Check the NetLoader screen and local network.")
    print("Transfer finished. Check the Switch screen for the test results.")


if __name__=="__main__":
    main()
