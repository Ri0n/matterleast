# Sourced by linuxdeploy's AppRun. Keep host Kerberos and LDAP overrides.
export SASL_PATH="$this_dir/usr/lib/sasl2"
if [ -z "${LDAPCONF:-}" ] && [ ! -f /etc/ldap/ldap.conf ] && [ -f /etc/openldap/ldap.conf ]; then
    export LDAPCONF=/etc/openldap/ldap.conf
fi
if [ -z "${LDAPCONF:-}${LDAPTLS_CACERT:-}${LDAPTLS_CACERTDIR:-}${LDAPRC:-}" ] &&
   [ ! -f /etc/ldap/ldap.conf ] && [ ! -f "$HOME/.ldaprc" ] && [ ! -f "$HOME/ldaprc" ] && [ ! -f ldaprc ]; then
    for ca in /etc/ssl/certs/ca-certificates.crt /etc/pki/tls/certs/ca-bundle.crt /etc/ssl/ca-bundle.pem; do
        if [ -r "$ca" ]; then
            export LDAPTLS_CACERT="$ca"
            break
        fi
    done
fi
