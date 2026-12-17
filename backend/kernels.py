"""C′ analytic kernels and reversible call plan extracted from offline lowering."""

from pathlib import Path

import codec as e
import grammar

core = (
    Path(__file__).resolve().parent.parent / "data/shadows_analytic_core.cprime"
).read_text()
analytic = "e π exp ln sqrt σ sin cos tan arcsin arccos arctan sinh cosh tanh arsinh arcosh artanh logₓ(y) pow hypot".split()


def plan(t):
    steps = []
    post = []
    n = 1

    def visit(t, p):
        nonlocal n
        k = len(t.args)
        size = 3 if k == 2 else 2
        ports = tuple(range(n, n + size))
        n += size
        steps.append(
            e.AddressedStep(
                "T" if size == 3 else "D",
                target=p,
                operand_bindings=(("tag", t.tag), ("arity", str(k))),
            )
        )
        args = [visit(a, ports[j]) for j, a in enumerate(t.args)]
        steps.append(e.AddressedStep("B", owner=p, endpoints=ports))
        post.append((t.name, args))
        steps.append(e.AddressedStep("R", target=p))
        return len(post) - 1

    visit(t, 0)
    return steps, post


def recover(steps):
    it = iter(steps)

    def read():
        node = next(it)
        tag, k = [v for _, v in node.operand_bindings]
        args = tuple(read() for _ in range(int(k)))
        next(it)
        next(it)
        return grammar.Call(tag, args)

    try:
        t = read()
    except (StopIteration, KeyError, IndexError) as err:
        raise ValueError("bad frame") from err
    if plan(t)[0] != list(steps):
        raise ValueError("invalid frame layout")
    return t


helpers = """
ratio rootq(ratio x){
 ratio l=0;ratio h=x+1;ratio j=0;
 while(j<36){ratio m=normalize((l+h)/2);if(m*m<x){l=m;}else{h=m;}j=j+1;}
 return normalize((l+h)/2);
}
ratio rawq(ratio op,ratio x,ratio y){
 if(op==5){return rootq(x);}
 if(op==21){return rootq(x*x+y*y);}
 // Refine e and pi before the shared 12-place rational quantization.
 ratio degree=12;
 if(op<3){degree=24;}
 if(op==7 || op==8){if(4<iv_abs(x)){degree=24;}}
 ratio box=iv_eval_checked(op,normalize(x),normalize(y),degree);
 ratio l=enclosure_lower(box);ratio h=enclosure_upper(box);
 return normalize(floor(normalize((l+h)/2)*1000000000000)/1000000000000);
}
ratio atanq(ratio t){
 if(t<0){if(t<(0-1/2)){return (0-rawq(2,0,0)/4)-rawq(12,(0-t-1)/(1-t),0);}return 0-rawq(12,0-t,0);}
 if(1/2<t){return rawq(2,0,0)/4+rawq(12,(t-1)/(t+1),0);}
 return rawq(12,t,0);
}
ratio approx(ratio op,ratio x,ratio y){
 if(op==12){return atanq(x);}
 if(op==10){return atanq(x/rootq(1-x*x));}
 if(op==11){return rawq(2,0,0)/2-atanq(x/rootq(1-x*x));}
 if(op==16){return rawq(4,x+rootq(x*x+1),0);}
 if(op==17){return rawq(4,x+rootq(x*x-1),0);}
 return rawq(op,x,y);
}
"""


def kernel(op, args, x, y):
    a, b, c, d = [v for i in args for v in (f"a{i}", f"b{i}")] + ["0"] * (
        4 - len(args) * 2
    )

    def iv(o, u=a, v=c):
        return f"approx({analytic.index(o) + 1},{u},{v})"

    if op in ("x", "y") and isinstance(x if op == "x" else y, tuple):
        return x if op == "x" else y
    z = {"x": x, "y": y, "1": "1", "2": "2", "−1": "(0-1)", "i": "0"}
    if op in z:
        return z[op], ("1" if op == "i" else "0")
    if op in ["+", "−", "avg"]:
        sign = "-" if op == "−" else "+"
        return tuple(
            f"({j}{sign}{k})" + ("/2" if op == "avg" else "")
            for j, k in [(a, c), (b, d)]
        )
    if op in ["half", "minus"]:
        return tuple(f"({q}/2)" if op == "half" else f"(0-{q})" for q in (a, b))
    if op in ["×", "sqr"]:
        if op == "sqr":
            c, d = a, b
        return f"({a}*{c}-{b}*{d})", f"({a}*{d}+{b}*{c})"
    if op in ["/", "inv"]:
        if op == "inv":
            a, b, c, d = "1", "0", a, b
        den = f"({c}*{c}+{d}*{d})"
        return f"({a}*{c}+{b}*{d})/{den}", f"({b}*{c}-{a}*{d})/{den}"
    if isinstance(x, tuple) or isinstance(y, tuple):
        if op in ("cosh", "sinh"):
            u, v = ("cosh", "sinh") if op == "cosh" else ("sinh", "cosh")
            return iv(u) + "*" + iv("cos", b), iv(v) + "*" + iv("sin", b)
        if op == "pow":
            return (
                f"({iv('pow')}*{iv('cos', f'({d}*{iv("ln")})')})",
                f"({iv('pow')}*{iv('sin', f'({d}*{iv("ln")})')})",
            )
        if op == "artanh":
            # atanh(z) = (Log(1+z) - Log(1-z))/2 on the principal branch.
            plus = iv("ln", f"((1+{a})*(1+{a})+{b}*{b})")
            minus = iv("ln", f"((1-{a})*(1-{a})+{b}*{b})")
            return f"({plus}-{minus})/4", f"(angle(1+{a},{b})-angle(1-{a},0-{b}))/2"
        if op == "logₓ(y)":
            # The logarithmic ln lane uses the real positive base e.
            denom = iv("ln", a)
            return (
                f"({iv('ln', f'({c}*{c}+{d}*{d})')})/(2*{denom})",
                f"angle({c},{d})/{denom}",
            )
        if op == "sqrt":
            h = iv("hypot", a, b)
            return f"rootq(({h}+{a})/2)", f"imagroot({h},{a},{b})"
    if op == "exp":
        return iv(op) + "*" + iv("cos", b), iv(op) + "*" + iv("sin", b)
    if op == "ln":
        return iv("ln", f"({a}*{a}+{b}*{b})") + "/2", f"angle({a},{b})"
    return iv(op), "0"


def generate(t, x, y, mode=None):
    steps, post = plan(t)
    code = ["int main(void){", "ratio z=dt_init(1);print(z);"]
    if mode:
        from continuation import compile_lane

        real, imag = compile_lane(code, post, x, y, mode)
        code.extend([f"ratio a0={real};", f"ratio b0={imag};"])
    j = 0
    for position, s in enumerate(steps):
        p = s.owner if s.op == "B" else s.target
        if s.op in "BR":
            for v in range(2 if s.op == "R" else len(s.endpoints)):
                code.append(f"print(dt_add(dt_exit({p},{v})));")
            if s.op == "R" and len(steps[position - 1].endpoints) == 3:
                code.append(f"print(dt_add(dt_exit({p},2)));")
        if s.op == "B" and not mode:
            op, args = post[j]
            a, b = kernel(op, args, x, y)
            code.extend([f"ratio a{j}={a};", f"ratio b{j}={b};"])
            j += 1
        code.append(f"print({s.op}({p}));")
    if mode:
        j = 1
    code.extend([f"print(a{j - 1});print(b{j - 1});print(dt_clock());return 0;}}"])
    return (
        core
        + helpers
        + """
ratio signedmag(ratio v,ratio x){
 if(x<0){return 0-iv_abs(v);}return iv_abs(v);
}
ratio crealroot(ratio h,ratio a,ratio b){
 if(b==0 && a==0){return 0;}
 if(a<0){return iv_abs(b)/(2*rootq((h-a)/2));}
 return rootq((h+a)/2);
}
ratio imagroot(ratio h,ratio a,ratio b){
 if(b==0 && a==0){return 0;}
 // Avoid cancellation in h-a for inputs close to the positive real axis.
 if(0<a){return b/(2*rootq((h+a)/2));}
 if(b<0){return 0-rootq((h-a)/2);} return rootq((h-a)/2);
}
ratio angle(ratio a,ratio b){
 if(a*a<b*b){if(b<0){return (0-approx(2,0,0)/2)-atanq(a/b);}return approx(2,0,0)/2-atanq(a/b);}
 if(b<0){if(a==0){return 0-approx(2,0,0)/2;} if(a<0){return approx(12,b/a,0)-approx(2,0,0);}}
 if(a==0){return approx(2,0,0)/2;}
 if(a<0){return approx(12,b/a,0)+approx(2,0,0);}
 return approx(12,b/a,0);
}
"""
        + "\n".join(code)
    )
