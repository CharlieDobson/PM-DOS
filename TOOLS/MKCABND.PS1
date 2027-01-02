# ===================================================================
# MKCABND.PS1 - build DISK\CACERT.BND, the CA trust bundle PM-DOS
# ships for HTTPS certificate verification.
#
# The bundle is a plain concatenation of DER root certificates - the
# exact form CMD\NET\TLS\TLSHS.C's ca_next() walks.  It holds every
# root Microsoft trusts for web sites that PM-DOS can use.  The roots
# come from the Windows Update root list, fetched when the script runs
# (certutil -generateSSTFromWU), so running the script again is the
# whole update.  A root is taken when
#
#   - the list marks it for Server Authentication,
#   - the list has not disallowed it, for everything or for servers,
#   - today is inside its dates, and
#   - its public key is one the TLS port can use: RSA of up to 4096
#     bits, or EC on P-256 or P-384.
#
# A root the list trusts only for certificates issued before some date
# is taken too; the port does not check that date.
#
#   powershell -ExecutionPolicy Bypass -File TOOLS\MKCABND.PS1
#   powershell ... -File TOOLS\MKCABND.PS1 -Out somewhere\CACERT.BND
#   powershell ... -File TOOLS\MKCABND.PS1 -Sst saved.sst
#
# -Sst reads a list saved earlier by certutil instead of fetching one.
#
# The roots named below go first, in this order, and the rest follow by
# name.  A server's certificate is matched to a root by the issuer's
# name, so the order decides nothing but which roots a program with
# room for only part of the bundle still sees.  A named root that the
# rules above no longer take stops the script, and the existing bundle
# is left as it was: look at why before taking the name off.
#
# TCPIP.SYS takes a bundle of up to 512K (CA_MOST in DRV\TCPIP\TCPIP.C)
# and WGET the same (CA_ROOM in CMD\WGET\WGET.C).  The script stops
# before writing a bigger one.
# ===================================================================
param(
    [string]$Out = ( Join-Path $PSScriptRoot '..\DISK\CACERT.BND' ),
    [string]$Sst = ''
)
$ErrorActionPreference = 'Stop'

$mostBytes = 0x80000        # CA_MOST and CA_ROOM

# name  ::  thumbprint - the roots that anchor the most servers, first
$first = @(
    @{ n = 'USERTrust RSA Certification Authority';             t = '2B8F1B57330DBBA2D07A6C51F70EE90DDAB9AD8E' },
    @{ n = 'USERTrust ECC Certification Authority';              t = 'D1CBCA5DB2D52A7F693B674DE5F05A1D0C957DF0' },
    @{ n = 'Sectigo Public Server Authentication Root R46';      t = 'AD98F9F3E47D753B65D482B3A45217BB6EF5E438' },
    @{ n = 'ISRG Root X1 (Lets Encrypt)';                        t = 'CABD2A79A1076A31F21D253635CB039D4329A5E8' },
    @{ n = 'ISRG Root X2 (Lets Encrypt, ECC P-384)';             t = 'BDB1B93CD5978D45C6261455F8DB95C75AD153AF' },
    @{ n = 'DigiCert Global Root CA';                            t = 'A8985D3A65E5E5C4B2D7D66D40C6DD2FB19C5436' },
    @{ n = 'DigiCert Global Root G2';                            t = 'DF3C24F9BFD666761B268073FE06D1CC8D4F82A4' },
    @{ n = 'DigiCert Global Root G3 (ECC P-384)';                t = '7E04DE896A3E666D00E687D33FFAD93BE83D349E' },
    @{ n = 'DigiCert High Assurance EV Root CA';                 t = '5FB7EE0633E259DBAD0C4C9AE6D38F1A61C7DC25' },
    @{ n = 'DigiCert Trusted Root G4';                           t = 'DDFB16CD4931C973A2037D3FC83A4D7D775D05E4' },
    @{ n = 'DigiCert Assured ID Root CA';                        t = '0563B8630D62D75ABBC8AB1E4BDFB5A899B24D43' },
    @{ n = 'GlobalSign Root CA (R1, ends 2028-01-28)';           t = 'B1BC968BD4F49D622AA89A81F2150152A41D829C' },
    @{ n = 'GlobalSign Root CA - R3';                            t = 'D69B561148F01C77C54578C10926DF5B856976AD' },
    @{ n = 'GlobalSign Root R46';                                t = '53A2B04BCA6BD645E6398A8EC40DD2BF77C3A290' },
    @{ n = 'GTS Root R1 (Google)';                               t = 'E1C950E6EF22F84C5645728B922060D7D5A7A3E8' },
    @{ n = 'GTS Root R4 (Google, ECC P-384)';                    t = '77D30367B5E00C15F60C3861DF7CE13B92464D47' },
    @{ n = 'Microsoft RSA Root Certificate Authority 2017';      t = '73A5E64A3BFF8316FF0EDCCC618A906E4EAE4D74' },
    @{ n = 'Microsoft ECC Root Certificate Authority 2017';      t = '999A64C37FF47D9FAB95F14769891460EEC4C3C5' },
    @{ n = 'Go Daddy Root Certificate Authority - G2';           t = '47BEABC922EAE80E78783462A79F45C254FDE68B' },
    @{ n = 'GoDaddy TLS Root CA - R1 (2025)';                    t = 'C6FC6A49610C09CB640E250CCB05CDE834660517' },
    @{ n = 'Starfield Root Certificate Authority - G2';          t = 'B51C067CEE2B0C3DF855AB2D92F4FE39D4E70F0E' },
    @{ n = 'Starfield Services Root Certificate Authority - G2'; t = '925A8F8D2C6D04E0665F596AFF22D863E8256F3F' },
    @{ n = 'Amazon Root CA 1';                                   t = '8DA7F965EC5EFC37910F1C6E59FDC1CC6A6EDE16' },
    @{ n = 'SSL.com TLS ECC Root CA 2022';                       t = '9F5FD91A546DF50C71F0EE7ABD1749988473E239' },
    @{ n = 'Entrust Root Certification Authority - G2';          t = '8CF427FD790C3AD166068DE81E57EFBB932272D4' },
    @{ n = 'Certum Trusted Network CA';                          t = '07E032E020B72C3F192F0628A2593A19A70F069E' },
    @{ n = 'IdenTrust Commercial Root CA 1';                     t = 'DF717EAA4AD94EC9558499602D48DE5FBCF03A25' }
)

Add-Type -Namespace MkCaBnd -Name Crypt -MemberDefinition @'
[DllImport( "crypt32.dll", SetLastError = true )]
public static extern bool CertGetCertificateContextProperty( IntPtr context, uint propId, byte[] data, ref uint size );
'@

# the properties the root list hangs on a certificate
$propUsage         = 9      # CERT_ENHKEY_USAGE_PROP_ID: what the root is trusted for
$propDisallowed    = 104    # CERT_DISALLOWED_FILETIME_PROP_ID: trusted for nothing from then on
$propDisallowedFor = 122    # CERT_DISALLOWED_ENHKEY_USAGE_PROP_ID: the uses taken away
$serverAuth        = '06-08-2B-06-01-05-05-07-03-01'     # 1.3.6.1.5.5.7.3.1 as the property holds the OID
$curves            = @( '06-08-2A-86-48-CE-3D-03-01-07', '06-05-2B-81-04-00-22' )     # P-256, P-384

# one property of a certificate from the list, or $null when the certificate has none
function Get-RootProperty( $cert, [uint32] $id ) {
    [uint32] $size = 0
    if ( -not [MkCaBnd.Crypt]::CertGetCertificateContextProperty( $cert.Handle, $id, $null, [ref] $size ) ) { return $null }
    $data = New-Object byte[] $size
    if ( -not [MkCaBnd.Crypt]::CertGetCertificateContextProperty( $cert.Handle, $id, $data, [ref] $size ) ) { return $null }
    return ,$data
}

function Test-ServerUse( $data ) {
    if ( $null -eq $data ) { return $false }
    return [BitConverter]::ToString( $data ).Contains( $serverAuth )
}

# can the TLS port use this root's public key?
function Test-KeyUsable( $cert ) {
    $kind = $cert.PublicKey.Oid.Value
    if ( $kind -eq '1.2.840.113549.1.1.1' ) {
        $key = [System.Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPublicKey( $cert )
        return ( $null -ne $key -and $key.KeySize -le 4096 )
    }
    if ( $kind -eq '1.2.840.10045.2.1' ) {
        return ( $curves -contains [BitConverter]::ToString( $cert.PublicKey.EncodedParameters.RawData ) )
    }
    return $false
}

# the Windows Update root list, every certificate with its properties
function Get-RootList {
    $list = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2Collection
    if ( $Sst ) {
        $list.Import( ( Resolve-Path -LiteralPath $Sst ).Path )
        return $list
    }
    $dir = Join-Path ( [IO.Path]::GetTempPath() ) ( 'MKCABND-' + [Guid]::NewGuid().ToString( 'N' ) )
    New-Item -ItemType Directory -Path $dir | Out-Null
    try {
        $file = Join-Path $dir 'ROOTS.SST'
        & certutil.exe -f -generateSSTFromWU $file | Out-Null
        if ( $LASTEXITCODE -ne 0 ) { throw 'certutil could not fetch the Windows Update root list' }
        $list.Import( $file )
    } finally {
        Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
    }
    return $list
}

$now = Get-Date
$taken = @{}
$listed = 0
foreach ( $cert in ( Get-RootList ) ) {
    $listed++
    if ( -not ( Test-ServerUse ( Get-RootProperty $cert $propUsage ) ) ) { continue }
    if ( $null -ne ( Get-RootProperty $cert $propDisallowed ) ) { continue }
    if ( Test-ServerUse ( Get-RootProperty $cert $propDisallowedFor ) ) { continue }
    if ( $cert.NotBefore -gt $now -or $cert.NotAfter -lt $now ) { continue }
    if ( -not ( Test-KeyUsable $cert ) ) { continue }
    $taken[$cert.Thumbprint] = $cert
}

# the named roots first, then the rest by name
$order = New-Object System.Collections.Generic.List[object]
$bad = 0
foreach ( $root in $first ) {
    if ( $taken.ContainsKey( $root.t ) ) {
        $order.Add( $taken[$root.t] )
        $taken.Remove( $root.t )
    } else {
        $bad++
        Write-Output ( "  NOT TAKEN           {0}" -f $root.n )
    }
}
$rest = @( $taken.Values | Sort-Object @{ Expression = { $_.GetNameInfo( 'SimpleName', $false ) } }, Thumbprint )
foreach ( $cert in $rest ) { $order.Add( $cert ) }

$bytes = New-Object System.Collections.Generic.List[byte]
foreach ( $cert in $order ) {
    $der = $cert.RawData
    $bytes.AddRange( $der )
    Write-Output ( "  {0,6}  {1:yyyy-MM-dd}  {2}" -f $der.Length, $cert.NotAfter, $cert.GetNameInfo( 'SimpleName', $false ) )
}

$full = [IO.Path]::GetFullPath( $Out )
if ( $bad -gt 0 ) {
    throw ( "{0} named root(s) not in the list, or no longer trusted for servers; {1} not written" -f $bad, $full )
}
if ( $bytes.Count -gt $mostBytes ) {
    throw ( "{0} bytes is more than TCPIP.SYS and WGET take ({1}); {2} not written" -f $bytes.Count, $mostBytes, $full )
}
[IO.File]::WriteAllBytes( $full, $bytes.ToArray() )

Write-Output ''
Write-Output ( "{0} roots of the list's {1}, {2} bytes -> {3}" -f $order.Count, $listed, $bytes.Count, $full )
