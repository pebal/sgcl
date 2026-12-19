# A client of Python's smtplib, the independent reader of net::smtp::server's
# replies for tests/net/smtp_smtplib.cpp: run, never read. One session on the
# port given, a line printed per step, smtplib's view of each reply:
#
#   smtplib_client.py PORT CA_FILE
#
# EHLO and the extensions smtplib parsed; STARTTLS (the server's certificate
# checked against CA_FILE, the name 127.0.0.1) and EHLO again; AUTH LOGIN and
# AUTH PLAIN as smtplib chooses them; NOOP, RSET, VRFY; a message whose lines
# begin with dots to two recipients, one refused; a message of 8-bit text to
# and from SMTPUTF8 addresses; a message over the SIZE announced; QUIT.
import smtplib
import ssl
import sys

port, ca = int(sys.argv[1]), sys.argv[2]


def features(s):
    return ",".join(sorted(s.esmtp_features.keys()))


s = smtplib.SMTP("127.0.0.1", port, local_hostname="client.example", timeout=30)
code, _ = s.ehlo()
print("ehlo", code)
print("features", features(s))
print("size", s.esmtp_features.get("size", ""))
code, _ = s.starttls(context=ssl.create_default_context(cafile=ca))
print("starttls", code)
code, _ = s.ehlo()
print("ehlo", code)
print("features", features(s))
print("auth", s.esmtp_features.get("auth", "").strip())
# AUTH LOGIN chosen by name, then the session's own choice in a second one
s.user, s.password = "pyuser", "pypass"   # what auth_login sends, as login() would set them
code, _ = s.auth("LOGIN", s.auth_login)
print("auth-login", code)
print("noop", s.noop()[0])
print("rset", s.rset()[0])
print("vrfy", s.verify("someone@example.com")[0])
dots = b"Subject: dots\r\n\r\n.one dot\r\n..two dots\r\n.\r\n. \r\nlast\r\n"
refused = s.sendmail("from@example.com", ["to@example.com", "refused@example.com"], dots)
print("refused", ",".join(f"{k}:{v[0]}" for k, v in sorted(refused.items())))
utf8 = "Subject: zażółć\r\n\r\ngęślą jaźń 日本語\r\n".encode("utf-8")
refused = s.sendmail("zażółć@example.com", ["日本@example.jp"], utf8, mail_options=["SMTPUTF8", "BODY=8BITMIME"])
print("utf8", len(refused))
try:
    s.sendmail("big@example.com", ["to@example.com"], b"Subject: big\r\n\r\n" + b"x" * 20000 + b"\r\n")
    print("oversize taken")
except smtplib.SMTPSenderRefused as e:
    print("oversize", e.smtp_code)
except smtplib.SMTPException as e:
    print("oversize error", type(e).__name__)
print("quit", s.quit()[0])

# A second session: smtplib's login() picks among what the server offers,
# a wrong password first (each mechanism it tries refused), then the right one
s = smtplib.SMTP("127.0.0.1", port, local_hostname="client.example", timeout=30)
s.starttls(context=ssl.create_default_context(cafile=ca))
s.ehlo()
try:
    s.login("pyuser", "wrong")
    print("wrong taken")
except smtplib.SMTPAuthenticationError as e:
    print("wrong", e.smtp_code)
code, _ = s.login("pyuser", "pypass")
print("login", code)
print("quit", s.quit()[0])
