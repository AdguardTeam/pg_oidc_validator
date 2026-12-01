#pragma once

// Test-only keys. They are generated for this test suite and are not used by any
// deployment. Tokens are signed locally with jwt-cpp; no network access happens.

inline constexpr const char* rsa_key_a_pem = R"PEM(-----BEGIN PRIVATE KEY-----
MIIEvwIBADANBgkqhkiG9w0BAQEFAASCBKkwggSlAgEAAoIBAQDltpfk2S6yTYfW
wu4hNXnh4BhOw11igEzOhQ+/kNaP1JOBpCAZ85iwZ+UwhvY8rYFgS31l4dl4a4kN
gz5UVilXxiXVuo+y6nfm4n7nacibfmfTQGsaoSw35Twt3tW/N0oe9s1RGomUyFSQ
nDhfqs8lz8JB7ychR8NNVCTnMz/+uUQTji0tkM4aonV6ArOVMXolC13GFhRx/2yP
mzaRDeOB1ZeC2A2//iXSxCKh6xwTnAXLrlltpzDSVb7LX/0cDm9PJYJhK2pxee0i
Ad4DzUTwuXwImOZ6SPI0ncqTbaMBz4pS5IRMM/yFuFYRUgDtKkuzYzjfXRoFJU3a
dp4mXfWzAgMBAAECggEAcm+exuZ9EV13XQFaERgrYl+5rE8+L+p7mOyH1maoxRlg
7JYfWd5VRBhWAHFTrRHAoICq9Tzokkl8CsvFms0bpnrzcUCSAs80sURHdTBpPDFi
NsbiNG9zcFsWOkHHGQ3Jspg/23YNcR3Fpw70NJCKxqrz+tXRmA5AmL7g7X7GFDY0
ioQ5T4GVLmvD3UDTrF3Ep4JgxfQI9LIS1wymP0GR/4WoXbV1UmQNPZmiYuLLdLnB
kD7GhN9qBz5Bl/axxvtg5cSThlePRcbOAv/sU2gubVYlVhENDfoj+JHyK2XZo1l8
ajmd4TQkFxxY4e5OMZcVP66ZmtafPTYuIup+JjCevQKBgQD8PmLH0yJHEZqWJ1uG
GDmbq5shMI74lw3Su5COalvXEly4uPzuz/bebAOi4dVmQ7p9xTv73Ma/NvuQcmJg
11mFqHkcF2k6iDDxtUWGxcgEGMsP5Qn4DNlvZvu1BYFTWiCp2VXoQKQj0/o/EhJZ
yNKbf2kjuDZ0s76b2GbcQbmalQKBgQDpIlDjs+5L8dtYLnL+6xrPDXxjXRHIgKpC
JvESrFUtOOWbh1RdEVWgSG1wO46fAo1p6lVxCMF+6XWINXHZTlaX1f+iaQ07vqkI
hVp0NGZBvLrhrN1YZE6ZLhpQUhlrsnaxfkXzABobL1BypkIyRHAZUJQWW2X4SDBB
fNIbNKiFJwKBgQCbnSU1n9SCwaJ7xdYZ2PIZTnoKtLlPNWlKu3oH0ifMfECFmWI5
NkVXnI11vBr51wjDNJ232NEoABScXWTB17kb0v68TNkXShPf2fQFnBi0JlOH/8Xx
qIOvzXm1iKrrMCv8fN8ZxF8+1zSIGm8FwvXjBmxno+q8fnM2FAAJG+cULQKBgQC/
wXMJJ4k8vC0vZd0+YgDGB5ClZfrnkTT5fnBRbKAOtzrcZz5z4nssgAZMByCzF3Vb
hdxLQeltyvbaVyNSmwXMk79VRdUVrCf6kz0oUaU+Ms8AKqBRQQgJJIuOP0kbdUn9
iiBc1FukupEQDEJseDBAEjAMB5di1XWjl9h1eiWWhwKBgQCCzM16ch7NBtck7MHG
2tC9iPfaigsHiTzLLxyNi/j4mXEkKeUPnY+HfqutC1hMU7a/x2NOCRRfL4UCUSwP
aaSqCAd48kUxo461RupUE0GUhFpZvh/n4qEPICpfaURnnvg/LI91xVDGW+jzhNKC
Z1L5f+BpGMx6DcDyZyg3damVTA==
-----END PRIVATE KEY-----
)PEM";

inline constexpr const char* rsa_key_b_pem = R"PEM(-----BEGIN PRIVATE KEY-----
MIIEvgIBADANBgkqhkiG9w0BAQEFAASCBKgwggSkAgEAAoIBAQCo5J7W2b8od+zN
EbYFc0jdT6t1sjbw1Hm+csuWOsDULr4ZdoOaimZ/xSEgUIuHKVU/KaHDd2EMwYUV
K8yll0o5gHJ4hnhwpBpGBkJNkOfki3Rgey7+l8ovvGQqOub349Vu/lmjkVZPoSi2
sF/TbI0ZDW0BLfeZ/H2QI4Td+JkU4uSnyQKXDAJe/hFPja6E3bABUMpB7ODQl9Nb
wmoPQnXL6qR3EAphk27jzAS2X4jbeXeKaGC3VnBKOISNeJtGXAqEz8XZgH21n2bs
9jiwSOWhw4/+l+Gy9YRtEFW35Ma+FYUcsXTZ3/wj1i+5w796Vpaiu/8htNEl3dez
YVgC8t/1AgMBAAECggEADOL4zarqn4NbAaCm006jEiPYkM/qykBkE6h9qTZNbUMt
xRKaYwnJXVlkuCr9InCAbSPXkGsE8Cy5404mvMHI649F7LVR7kJPMOWcXH/Aeds8
I3pysQFS74Z/3AsHgYWUTPZCT60wuT2yNhJKFX80WuN/3DWuLUUrLXrQUgF8aK/x
aPGxGxRNwazkgvu7G4iFXimevzZtuIiZ03ZPc3OeyGbiLW8Ds/YGk+rDsBrvZNq3
qeVhi+la6bjntMPVo/TwYDPalT1WiP5rbMaYPrAsc6iquyPJe/sxDv/tM9SyGzaF
NkCLwiQ6c1GkUFgsesocruTElCjrqUrffnV3tEoAdwKBgQDi/SklyW2Q1fOuo/7c
VXIzDvAQlYeSxj8UULoi0Gg+q+smwnTibnVaKxPHZFwmZUzcf3ptAiuknQV0ftHg
lcOGh80x1j6GvBxd914JtsO1qqTNfm+gDp7ce7UnvR3AyyLXndv9y22n9QJMODyH
RWKKmRsjlYs6Lf56z0RpyUoaOwKBgQC+ep/B8AbJfTuF33uRLgfx10VQp9siHf0w
/+qDTy4Pf7/gmQceetlZjlahkQ2swZQe6jaz7fKEDQusA4OqZRrXOVTb/OnesPiV
JYMJ+M7F2M6Edlo96qVKETM8vHPv6g8lWrPhdJTAsCQnzPbpAp/BjHwm/KM859I3
eelEPr4bjwKBgQCrJmXLNxjlF1149fCqI8dK1l2Os6CYu+A+KixfKbMgZjKVdBP7
03uqtEZilrqgvMr6iyg9X2CW60p8r08CvwnBu02t4TQeFWJyO51tR6BDr1o6E7aJ
Ad0otCJAx2jSwJgR6dZBhAy3kpbb7588A8YsaQs8hnqHMLzrzrJv7TVxlwKBgGCL
wuIICUijg0INzpH9pOU92dJR4k5eqPDnJjS8M3qDo/vxVJxsZDJyZRKrdST1UWCC
EowMtXmdKyda+Kera3lfg9WlUd0gEj92rf6l8Bh0FekqG/96KaFrKm9Ejfcyyc6D
NN23u5YXMZxC1XuxaswtqtgQAaVjUzfvQP7oVm+dAoGBALftSAKQwzXnZxCPQPre
IU6pUi0NfJ+Yv+4/NCvDKCQAXve9UQqZAADFpjec7HGo/+OrxlxXXgUt6q/1LwQA
hmu7srah6u+bhWVohGDjog4hOo5tGsRMsPhhE2FYiMSuc46L0vi3QtVjOV7upfWC
OA48ErjHnnzdpUl4rz6jaHaz
-----END PRIVATE KEY-----
)PEM";

inline constexpr const char* ec_key_pem = R"PEM(-----BEGIN PRIVATE KEY-----
MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgaOseHdCCTumrn6eQ
Zfz2YNz6UJuLmoCkicd8wAFMRWShRANCAAS9tTjad3aKkBfeLaT/dwqcSxmD99BX
E1JpSX/CextPwM1mLYvK+eP6UFgK1viNkgChuN8l8QfFZ5tdM8MDrVAB
-----END PRIVATE KEY-----
)PEM";

inline constexpr const char* jwks_json =
    R"JSON({"keys":[{"kty":"RSA","kid":"key-a","alg":"RS256","use":"sig","n":"5baX5Nkusk2H1sLuITV54eAYTsNdYoBMzoUPv5DWj9STgaQgGfOYsGflMIb2PK2BYEt9ZeHZeGuJDYM-VFYpV8Yl1bqPsup35uJ-52nIm35n00BrGqEsN-U8Ld7VvzdKHvbNURqJlMhUkJw4X6rPJc_CQe8nIUfDTVQk5zM__rlEE44tLZDOGqJ1egKzlTF6JQtdxhYUcf9sj5s2kQ3jgdWXgtgNv_4l0sQioescE5wFy65Zbacw0lW-y1_9HA5vTyWCYStqcXntIgHeA81E8Ll8CJjmekjyNJ3Kk22jAc-KUuSETDP8hbhWEVIA7SpLs2M4310aBSVN2naeJl31sw","e":"AQAB"},{"kty":"RSA","kid":"key-b","alg":"RS256","use":"sig","n":"qOSe1tm_KHfszRG2BXNI3U-rdbI28NR5vnLLljrA1C6-GXaDmopmf8UhIFCLhylVPymhw3dhDMGFFSvMpZdKOYByeIZ4cKQaRgZCTZDn5It0YHsu_pfKL7xkKjrm9-PVbv5Zo5FWT6EotrBf02yNGQ1tAS33mfx9kCOE3fiZFOLkp8kClwwCXv4RT42uhN2wAVDKQezg0JfTW8JqD0J1y-qkdxAKYZNu48wEtl-I23l3imhgt1ZwSjiEjXibRlwKhM_F2YB9tZ9m7PY4sEjlocOP_pfhsvWEbRBVt-TGvhWFHLF02d_8I9YvucO_elaWorv_IbTRJd3Xs2FYAvLf9Q","e":"AQAB"},{"kty":"EC","kid":"ec-key","crv":"P-256","alg":"ES256","use":"sig","x":"vbU42nd2ipAX3i2k_3cKnEsZg_fQVxNSaUl_wnsbT8A","y":"zWYti8r54_pQWArW-I2SAKG43yXxB8Vnm10zwwOtUAE"}]})JSON";

// A JWK Set that contains no keys this module may use.
inline constexpr const char* jwks_without_usable_keys =
    R"JSON({"keys":[{"kty":"oct","kid":"symmetric","k":"c2VjcmV0"},{"kty":"RSA","kid":"enc-only","use":"enc","n":"AQAB","e":"AQAB"}]})JSON";
