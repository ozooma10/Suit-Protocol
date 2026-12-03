"""Apply helmet contact keys to a sampled wrist and its finger chains."""
import numpy as np
from scipy.spatial.transform import Rotation

from refine_helmet_clearance import axis_rotation, solve_arms, unit_axis

DIGITS = ("Thumb", "Index", "Middle", "Ring", "Pinky")
JOINTS = ("Biceps", "Forearm", "Wrist")
# millimetres along, across, inward; rotation vector in the same axes (degrees);
# then a base curl, middle curl, and base spread in degrees for each digit.
KEY_SIZE = 6 + 3 * len(DIGITS)


def axes(world, side):
    def pos(joint):
        return world[f"{side}_{joint}"][:3, 3]
    along = unit_axis((pos("Index") + pos("Pinky")) / 2 - pos("Wrist"))
    across = pos("Index") - pos("Pinky")
    normal = unit_axis(np.cross(along, across))
    if normal @ (world["C_Head"][:3, 3] - pos("Middle")) < 0:
        normal = -normal
    return np.column_stack((along, np.cross(normal, along), normal))


def about(rotation, pivot, shift=None):
    delta = np.eye(4)
    delta[:3, :3] = rotation
    delta[:3, 3] = pivot - rotation @ pivot
    if shift is not None:
        delta[:3, 3] += shift
    return delta


def hand_pose(world, side, key):
    """Return corrected world matrices and the rigid motion of each glove bone."""
    if len(key) != KEY_SIZE:
        raise ValueError("Unexpected wrist/finger contact key size")
    prefix = side + "_"
    wrist = prefix + "Wrist"
    basis = axes(world, side)
    angle = np.deg2rad(basis @ key[3:6])
    pivot = world[wrist][:3, 3]
    delta = about(Rotation.from_rotvec(angle).as_matrix(), pivot, basis @ key[:3] * .001)
    solved, _ = solve_arms(world, delta, (side,))
    corrected = {prefix + j: solved[prefix + j] for j in JOINTS}
    motion = {wrist: delta, prefix + "Cup": delta}
    corrected[prefix + "Cup"] = delta @ world[prefix + "Cup"]
    lower = prefix + "Forearm"
    forearm_delta = solved[lower] @ np.linalg.inv(world[lower])
    motion[lower] = forearm_delta
    for j in ("Wrist_Twist", "Wrist_Twist1", "Wrist_Twist2"):
        motion[prefix + j] = forearm_delta
    for i, digit in enumerate(DIGITS):
        base = prefix + digit
        curl, bend, spread = np.deg2rad(key[6 + 3*i:9 + 3*i])
        parent_delta = delta
        for j, joint_angle in enumerate((curl, bend)):
            name = base + (str(j) if j else "")
            pivot = world[name][:3, 3]
            segment = world[base + str(j+1)][:3, 3] - pivot
            hinge = unit_axis(np.cross(segment, basis[:, 2]))
            rotation = axis_rotation(hinge, joint_angle)
            if j == 0:
                rotation = axis_rotation(basis[:, 2], spread) @ rotation
            parent_delta = parent_delta @ about(rotation, pivot)
            motion[name] = parent_delta
            corrected[name] = parent_delta @ world[name]
        motion[base + "2"] = parent_delta
    return corrected, motion
