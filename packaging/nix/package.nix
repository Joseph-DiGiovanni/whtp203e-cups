{
  lib,
  stdenv,
  cups,
  pkg-config,
  python3,
}:

stdenv.mkDerivation {
  pname = "whtp203e-cups";
  version = "1.1.0";

  # Builds the checkout this file sits in.
  src = lib.cleanSource ../..;

  nativeBuildInputs = [ pkg-config ];
  buildInputs = [ cups ];
  nativeCheckInputs = [ python3 ];

  makeFlags = [ "PREFIX=${placeholder "out"}" ];
  doCheck = true;

  meta = {
    description = "CUPS driver for the Westinghouse WHTP203e thermal label printer";
    homepage = "https://github.com/Joseph-DiGiovanni/whtp203e-cups";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
  };
}
