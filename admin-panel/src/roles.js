/**
 * Who is allowed to do what in the ops panel.
 *
 * WHY THIS EXISTS
 * ---------------
 * `admin_users.role` has been in the schema from the start, it is signed into
 * every JWT, and it is returned to the browser on login. Nothing has ever
 * checked it. Every authenticated account could do everything, including delete
 * a customer and cascade away their installations, devices and tickets.
 *
 * A role field that looks like a control but is not one is worse than no field
 * at all: someone will create a "support" account believing it is limited, and
 * it will not be. Either the field means something or it should not be there.
 * It clearly wants to mean something, so it now does.
 *
 * WHAT IS ENFORCED
 * ----------------
 * Deletion only. Support staff legitimately create tickets, update
 * installations and edit customers — that is the job. Removing a customer
 * record cascades and is not undoable from the UI, so it is the one action
 * worth reserving.
 *
 * The panel is already read-only with respect to devices, so there is no
 * device-facing privilege to divide up here.
 *
 * No dependencies on purpose: express, jsonwebtoken and better-sqlite3 cannot
 * be built in every environment this repo is worked on in, and a rule about who
 * may delete things should be testable without a database.
 */

/** Roles that exist, most privileged first. */
const ROLES = ['owner', 'support'];

/** Actions that are not available to every authenticated user. */
const PRIVILEGED = Object.freeze({
    'customer:delete': ['owner'],
});

/**
 * @param {string|undefined} role  Role from the caller's token.
 * @param {string} action          Key in PRIVILEGED.
 * @returns {boolean}
 */
function can(role, action) {
    const allowed = PRIVILEGED[action];
    // An unknown action is refused rather than allowed. A typo in a route
    // should lock the door, not open it.
    if (!allowed) return false;
    return allowed.includes(role);
}

/**
 * Express middleware factory: refuse the request unless the caller's role
 * permits @p action.
 *
 * Must be mounted after the `auth` middleware, which is what puts `req.user`
 * there. With no `req.user` it refuses — a missing token must not read as a
 * missing restriction.
 */
function requireCan(action) {
    return function (req, res, next) {
        if (!req.user || !can(req.user.role, action)) {
            return res.status(403).json({ error: 'Your role cannot perform this action' });
        }
        next();
    };
}

module.exports = { ROLES, PRIVILEGED, can, requireCan };
