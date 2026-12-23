.pragma library

// Lookups over the session's stack lists ({id, name, icon, ...} arrays).

function findById(stacks, id) {
    return (stacks || []).find(stack => stack.id === id) || null
}

function displayName(stack) {
    return stack ? (stack.name || stack.id) : ""
}
