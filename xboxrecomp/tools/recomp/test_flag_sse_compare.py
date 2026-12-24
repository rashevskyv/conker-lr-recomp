"""SSE compare flags: LAHF after ucomiss, and a comiss consumer after a join."""
from tools.recomp import config
from tools.recomp.translator import FunctionTranslator

BASE = 0x10000


def translate(image):
    config._install([config.Section('.text', BASE, len(image), 0, len(image), True)],
                    entry_point=BASE, kernel_thunk_addr=BASE,
                    origin='sse-compare-test')
    db = {BASE: {'start': hex(BASE), 'end': BASE + len(image),
                 '_addr': BASE, 'size': len(image)}}
    return FunctionTranslator(image, db).translate_function(BASE, db[BASE])


def test_lahf_after_ucomiss_loads_the_compare():
    # ucomiss xmm0, xmm1; lahf; test ah, 0x44; jnp +1; nop; ret
    code = translate(bytes.fromhex('0f2ec1' '9f' 'f6c444' '7b01' '90' 'c3'))
    assert 'SET_HI8(eax,' in code, code
    assert '_fca == _fcb' in code, code
    assert 'lahf - load AH' not in code, code


def test_cmovp_and_cmovnp_after_lahf_read_the_parity():
    # ucomiss xmm0, xmm1; lahf; test ah, 0x44; mov eax, ebx; cmovnp eax, ecx; ret
    # (Conker 0x00266E2B: without the move an unset timer counted as running,
    # so every local match ended one second after it started.)
    code = translate(bytes.fromhex('0f2ec1' '9f' 'f6c444' '8bc3' '0f4bc1' 'c3'))
    assert '!RECOMP_PARITY8((_fa) & (_fb)))) eax = ecx; /* cmovnp */' in code, code
    # the same with cmovp (Conker 0x0014402E)
    code = translate(bytes.fromhex('0f2ec1' '9f' 'f6c444' '8bc3' '0f4ac1' 'c3'))
    assert 'if (RECOMP_PARITY8((_fa) & (_fb))) eax = ecx; /* cmovp */' in code, code


def test_jb_after_two_comiss_predecessors():
    # test ecx, ecx; jz alt; comiss xmm0, xmm1; jmp join;
    # alt: comiss xmm2, xmm0; join: jb +1; nop; ret
    code = translate(bytes.fromhex('85c9' '7405' '0f2fc1' 'eb03' '0f2fd0'
                                   '7201' '90' 'c3'))
    assert '(_fca < _fcb)' in code, code
    assert '_flags /* jb' not in code, code
