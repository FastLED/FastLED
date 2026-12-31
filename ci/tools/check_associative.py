"""Resolved map subscripts and dropped associative writes in owned source."""

import re
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True, order=True, slots=True)
class Access:
    path: str
    line: int
    column: int
    kind: str


_BINDING = re.compile(
    r'^(.+?):(\d+):(\d+): note: "(map_subscript|unchecked_write|legacy_write)" binds here$',
    re.MULTILINE,
)
_MAPS = (
    '"::fl::MapRedBlackTree", "::fl::flat_map", "::fl::unordered_map", '
    '"::fl::unordered_map_small", "::fl::HashMapLru"'
)


def build_matchers(file_regex: str) -> str:
    scope = f'isExpansionInFileMatching("{file_regex}")'
    # Resolve the actual declaration. A check on a legacy map call does
    # not prevent copying its arguments before the result becomes available.
    legacy = (
        'hasAnyName("insert", "emplace", "insert_or_assign", "update", '
        '"insert_or_update", "emplace_hint")'
    )
    containers = f'ofClass(cxxRecordDecl(hasAnyName({_MAPS}, "::fl::unordered_set")))'
    # A public convenience method can delegate to the backing container.
    # Check its caller separately, including uses inside unrelated wrappers.
    outside = f"unless(hasAncestor(cxxMethodDecl({containers})))"
    write = (
        f"{scope}, callee(cxxMethodDecl(anyOf("
        'allOf(hasAnyName("insert", "emplace"), '
        'ofClass(cxxRecordDecl(hasName("::fl::unordered_set")))), '
        'hasAnyName("try_emplace", "try_set", "get_or_insert_default")), '
        f"{containers}))"
    )
    # Ignore temporary cleanup wrappers. Match the body, never a condition.
    call = f'cxxMemberCallExpr({write}).bind("unchecked_write")'
    operand = f"expr(ignoringParenImpCasts({call}))"
    # The left comma operand is discarded even if the whole expression is
    # consumed. The right operand and ternary arms inherit the outer context.
    branch = (
        f"expr(ignoringImplicit(ignoringParenImpCasts(anyOf({call}, "
        f'binaryOperator(hasOperatorName(","), hasRHS({operand})), '
        f"conditionalOperator(eachOf(hasTrueExpression({operand}), "
        f"hasFalseExpression({operand})))))))"
    )
    return (
        f"match callExpr({scope}, callee(cxxMethodDecl("
        'hasOverloadedOperatorName("[]"), unless(isConst()), '
        f'ofClass(cxxRecordDecl(hasAnyName({_MAPS})))))).bind("map_subscript")\n'
        f"match cxxMemberCallExpr({scope}, {outside}, callee(cxxMethodDecl({legacy}, "
        f'ofClass(cxxRecordDecl(hasAnyName({_MAPS})))))).bind("legacy_write")\n'
        # A comma inside a type location (e.g. decltype), sizeof or
        # noexcept is unevaluated, except in a variable-length array bound.
        'match binaryOperator(hasOperatorName(","), '
        "anyOf(hasAncestor(typeLoc(loc(variableArrayType()))), "
        "unless(anyOf(hasAncestor(typeLoc()), "
        "hasAncestor(unaryExprOrTypeTraitExpr())))), "
        # These stay unevaluated even when nested inside such a bound.
        "unless(hasAncestor(typeLoc(loc(decltypeType())))), "
        "unless(hasAncestor(unaryExprOrTypeTraitExpr("
        "unless(hasArgumentOfType(variableArrayType()))))), "
        f"unless(hasAncestor(cxxNoexceptExpr())), hasLHS({operand}))\n"
        f"match compoundStmt(forEach({branch}))\n"
        f"match explicitCastExpr(hasType(voidType()), hasSourceExpression({branch}))\n"
        f"match stmt(anyOf(caseStmt(has({branch})), defaultStmt(has({branch})), "
        f"labelStmt(has({branch}))))\n"
        f"match forStmt(eachOf(hasLoopInit({branch}), hasIncrement({branch})))\n"
        f"match ifStmt(eachOf(hasThen({branch}), hasElse({branch})))\n"
        f"match stmt(anyOf(forStmt(hasBody({branch})), whileStmt(hasBody({branch})), "
        f"doStmt(hasBody({branch})), cxxForRangeStmt(hasBody({branch}))))\n"
    )


def owned_path(path: str, root: Path) -> str | None:
    """Use the expansion location, even when an example includes library headers."""
    source = (root / path.replace("\\", "/")).resolve()
    if not source.is_relative_to(root / "src") or source.suffix.lower() == ".ino":
        return None
    relative = source.relative_to(root)
    if {"third_party", "vendor", "vendored", "examples"} & set(relative.parts):
        return None
    return relative.as_posix()


def parse_hits(output: str, root: Path) -> set[Access]:
    return {
        Access(path, int(match[2]), int(match[3]), match[4])
        for match in _BINDING.finditer(output)
        if (path := owned_path(match[1], root)) is not None
    }
